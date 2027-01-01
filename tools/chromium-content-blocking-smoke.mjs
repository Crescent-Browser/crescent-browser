#!/usr/bin/env node
// Copyright 2026 Crescent Authors. MIT License.
// Live check of the built-in blocking extension in a test copy of the browser (docs/implementation-status.md, "Blocking ads, trackers and cookie banners on the
// computer"): the rules reach the Profile, ad and tracker requests are stopped before they reach the (loopback) server, a cookie banner is hidden and a scroll lock
// undone, a switch off and a site off are honoured and come from the browser's preferences, another Profile is unaffected, a blocker the person installed keeps
// its 330,000 rules next to ours, and the browser reaches no host outside the fixture.
//
//   node tools/chromium-content-blocking-smoke.mjs [<browser executable>] [<result.json>]
//
// Synthetic Profiles in a scratch folder only. Every name but the fixture's resolves to nothing: the "ad" and "tracker" hosts are real host names taken from the
// lists and mapped to this computer's loopback server, so nothing blocked here is a real ad server. The scratch folder is removed at the end.
import assert from 'node:assert/strict';
import {mkdtemp, mkdir, readFile, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {join, resolve} from 'node:path';
import {fileURLToPath} from 'node:url';
import {findTestBrowser} from './chromium-test-process.mjs';

const root = resolve(fileURLToPath(import.meta.url), '../..');
const app = await findTestBrowser(process.argv[2]);
const reportPath = process.argv[3] ?? join(root, 'build/content-blocking-result.json');
const work = await mkdtemp(join(tmpdir(), 'crescent-blocking-'));
process.env.CRESCENT_DNR_APP = app;
process.env.CRESCENT_DNR_WORK = work;
const H = await import('../research/content-blocking/dnr-measurement/harness.mjs');
const {sleep, waitFor} = H;

const EXTENSION = JSON.parse(await readFile(join(root, 'chromium/crescent/content_blocking/extension/manifest.json'), 'utf8'));
const DATA = join(root, 'chromium/crescent/content_blocking/extension');
const EXT_ID = 'hfipjdgedlmlcedooenenamigjaejjog';
const lists = JSON.parse(await readFile(join(DATA, 'lists-manifest.json'), 'utf8'));
const EXPECTED_RULES = lists.lists.filter(l => l.file.startsWith('rules-')).reduce((sum, l) => sum + l.ruleCount, 0);
const hiding = JSON.parse(await readFile(join(DATA, 'hiding-cookie-banners.json'), 'utf8'));
const checks = [], scenarios = {};
const ok = (name, detail) => { checks.push(name); if (detail !== undefined) scenarios[name] = detail; };

// ------------------------------------------------------------------------------------------------------------------------------------- fixtures

// Real host names the lists block outright (a rule that names the host and nothing else), so a request to one is stopped by the lists and by nothing in the page.
async function hostsOf(file, count) {
  const rules = JSON.parse(await readFile(join(DATA, file), 'utf8'));
  const hosts = [];
  for (const r of rules) {
    const c = r.condition;
    if (r.action.type === 'block' && r.priority === 1 && Object.keys(c).length === 1 && c.requestDomains) {
      for (const h of c.requestDomains) if (/^[a-z0-9-]+\.(com|net|io)$/.test(h) && hosts.length < count) hosts.push(h);
    }
  }
  return hosts;
}
const AD_CANDIDATES = await hostsOf('rules-ads.json', 40);
const TRACKER_CANDIDATES = await hostsOf('rules-trackers.json', 40);
assert.ok(AD_CANDIDATES.length >= 20 && TRACKER_CANDIDATES.length >= 20, 'not enough candidate hosts');

// An id the cookie list hides on every page, and a selector it hides on one site.
const COOKIE_ID = Object.keys(hiding.genericByToken).filter(t => t.startsWith('#') && /^#[a-z]*cookie[a-z]*$/.test(t) && hiding.genericByToken[t].includes(t)).sort()[0].slice(1);
const SITE_ENTRY = Object.entries(hiding.sites).filter(([d, s]) => /^[a-z0-9]+\.(com|org|net)$/.test(d) && s.some(x => /^#[a-z]+$/.test(x))).sort()[0];
assert.ok(COOKIE_ID && SITE_ENTRY, 'no cookie selector found');
const [SITE_DOMAIN, SITE_SELECTORS] = SITE_ENTRY;
const SITE_ID = SITE_SELECTORS.find(x => /^#[a-z]+$/.test(x)).slice(1);

const GIF = Buffer.from('R0lGODlhAQABAIAAAP///wAAACH5BAEAAAAALAAAAAABAAEAAAICRAEAOw==', 'base64');
const hits = [];   // every request the fixture server saw: the host name asked for, the path and the time
const pageServer = createServer((req, res) => {
  const host = (req.headers.host || '').split(':')[0];
  const url = new URL(req.url, `http://${host}`);
  hits.push({at: Date.now(), host, path: url.pathname});
  const send = (type, body) => { res.writeHead(200, {'content-type': type, 'cache-control': 'no-store', 'access-control-allow-origin': '*'}); res.end(body); };
  if (url.pathname === '/page.html') return send('text/html', pageHtml(ads, trackers));
  if (url.pathname === '/lock.html') return send('text/html', lockHtml());
  if (url.pathname === '/modal.html') return send('text/html', modalHtml());
  // real site data: a cookie and a localStorage entry on the origin that asks (the group clears below must delete them)
  if (url.pathname === '/data.html') return send('text/html', '<!doctype html><title>data</title><script>document.cookie = "crescent_fixture=1; path=/"; localStorage.setItem("crescent_fixture", "1");</script><p>data</p>');
  if (url.pathname === '/read.html') return send('text/html', '<!doctype html><title>read</title><p>read</p>');
  // a slow page: the response is held 3 s, so a navigation to it is pending (not committed) for that long
  if (url.pathname === '/slow.html') { setTimeout(() => send('text/html', '<!doctype html><title>slow</title><p>slow</p>'), 3000); return; }
  if (url.pathname === '/late.html') return send('text/html', lateHtml());
  if (url.pathname.endsWith('.gif')) return send('image/gif', GIF);
  if (url.pathname.endsWith('.js')) return send('text/javascript', url.pathname === '/own.js' ? 'window.__own = 1;' : 'window.__thirdParty = 1;');
  return send('text/plain', 'ok');
});
await new Promise(r => pageServer.listen(0, '127.0.0.1', r));
const PORT = pageServer.address().port;

function pageHtml(ads, trackers, extra = '') {
  return `<!doctype html><html><head><title>fixture</title></head><body>
<div id="${COOKIE_ID}" style="height:40px;background:#ccc">cookie banner (generic selector)</div>
<div id="${SITE_ID}" style="height:40px;background:#ddd">banner (site selector)</div>
${ads.map((h, i) => `<script src="http://${h}:${PORT}/ad${i}.js"></script><img src="http://${h}:${PORT}/ad${i}.gif">`).join('\n')}
${trackers.map((h, i) => `<script src="http://${h}:${PORT}/t${i}.js"></script><img src="http://${h}:${PORT}/t${i}.gif">`).join('\n')}
<script src="/own.js"></script><img src="http://control.fixture.test:${PORT}/control.gif">
${extra}
</body></html>`;
}
function lockHtml() {
  return `<!doctype html><html><head><title>lock</title><style>html,body{height:100%}
body{overflow:hidden;position:fixed;top:-300px;width:100%;margin:0}.tall{height:3000px;background:linear-gradient(#fff,#888)}</style></head>
<body><div id="${COOKIE_ID}" style="height:60px;background:#ccc">cookie banner</div><div class="tall">long page behind the banner</div></body></html>`;
}

// A page whose banner we hide and which is not locked; seconds later it opens a dialog of its own and locks the scroll. The lock is the page's, not the banner's.
function modalHtml() {
  return `<!doctype html><html><head><title>modal</title></head><body>
<div id="${COOKIE_ID}" style="height:40px;background:#ccc">cookie banner</div><p>article</p>
<script>setTimeout(() => { const d = document.createElement('div'); d.id = 'pagedialog'; d.className = 'dialog'; d.textContent = 'dialog';
  document.body.appendChild(d); document.body.classList.add('modal-open'); document.body.style.overflow = 'hidden'; }, 2500);</script></body></html>`;
}
// A page that inserts its banner and locks the scroll in the same turn, after the document is done: the banner is new, and its lock is unlocked.
function lateHtml() {
  return `<!doctype html><html><head><title>late</title></head><body><p>article</p><div style="height:3000px;background:linear-gradient(#fff,#888)"></div>
<script>setTimeout(() => { const b = document.createElement('div'); b.id = ${JSON.stringify(COOKIE_ID)}; b.textContent = 'banner'; document.body.appendChild(b);
  document.body.style.overflow = 'hidden'; }, 1500);</script></body></html>`;
}

// ------------------------------------------------------------------------------------------------------------------------------- the browser

let ads = [], trackers = [];
const myHits = (hosts, since) => hits.filter(h => h.at >= since && hosts.includes(h.host));
const resolver = port => H.resolverRules({port, testHosts: [...AD_CANDIDATES, ...TRACKER_CANDIDATES, 'control.fixture.test', 'fixture.test', 'www.fixture.test', 'sub.fixture.test',
  'other.test', 'www.co.uk', 'www.org.uk', SITE_DOMAIN, `www.${SITE_DOMAIN}`]});

async function newProfile(name, {local = {}, prefs = {}} = {}) {
  const profile = await H.createProfile(name, {prefs});
  const statePath = join(profile.udd, 'Local State');
  const state = JSON.parse(await readFile(statePath, 'utf8'));
  await writeFile(statePath, JSON.stringify({...state, ...local}));
  return profile;
}
const sitesOffPrefs = sites => ({crescent: {content_blocking: {sites_off: sites}}});
const switchesLocal = (adsAndTrackers, cookieBanners) => ({crescent: {content_blocking: {ads_and_trackers: adsAndTrackers, cookie_banners: cookieBanners}}});

async function start(profile, extraArgs = [], url = 'about:blank') {
  const started = Date.now();
  const browser = await H.launch(profile, {resolver: resolver(PORT), extraArgs: ['--force-renderer-accessibility', ...extraArgs], url, netlogName: 'netlog'});
  browser.startedAt = started;
  return browser;
}

// The service worker targets of the extension that are running now. A worker that has gone idle has no target (an attached DevTools session keeps a worker running).
const runningWorkers = async browser => (await browser.cdp.send('Target.getTargets')).targetInfos.filter(t => t.type === 'service_worker' && t.url.startsWith(`chrome-extension://${EXT_ID}/`));

// The extension's service worker, attached on its own session. It sleeps when idle. A page wakes it only when the page finds no usable hiding index in storage (it reads its
// selectors there and does not ask the worker), so the page load below wakes it on a new Profile only; the browser's own start of the worker is what is usually found, and if it is
// not there the browser is asked to start it.
async function worker(browser) {
  const {cdp} = browser;
  const find = async () => (await runningWorkers(browser))[0];
  let target = await find();
  if (!target) {
    const wake = await H.openTab(browser, `http://fixture.test:${PORT}/page.html`);
    // the ServiceWorker domain exists on a page's session, not on the browser's
    await wake.send('ServiceWorker.enable').catch(() => {});
    await wake.send('ServiceWorker.startWorker', {scopeURL: `chrome-extension://${EXT_ID}/`}).catch(() => {});
    target = await waitFor(find, {timeout: 30000, what: 'the blocking extension\'s service worker'});
    await wake.close();
  }
  const {sessionId} = await cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true});
  await cdp.send('Runtime.enable', {}, sessionId);
  return {
    // lets go of the worker, so that it can go idle
    async detach() { await cdp.send('Target.detachFromTarget', {sessionId}).catch(() => {}); },
    async eval(expression) {
      const r = await cdp.send('Runtime.evaluate', {expression, awaitPromise: true, returnByValue: true}, sessionId, 60000);
      if (r.exceptionDetails) throw new Error(r.exceptionDetails.exception?.description || r.exceptionDetails.text);
      return r.result.value;
    },
  };
}
const dynamicCount = sw => sw.eval('chrome.declarativeNetRequest.getDynamicRules().then(r => r.length)');
const mirror = sw => sw.eval(`chrome.storage.local.get('crescentBlocking').then(r => r.crescentBlocking)`);
// The rules of the lists that the browser did not take (a regular expression it refuses for size, say), for the message of a failed run.
const shortfall = sw => sw.eval(`(async () => {
  const have = new Set((await chrome.declarativeNetRequest.getDynamicRules()).map(r => r.id));
  const out = [];
  for (const f of ['rules-ads.json', 'rules-trackers.json', 'rules-cookie-banners.json']) {
    for (const r of await (await fetch(chrome.runtime.getURL(f))).json()) if (!have.has(r.id)) out.push(r.condition.regexFilter || r.condition.urlFilter || r.id);
  }
  return out;
})()`);
const applied = sw => sw.eval(`chrome.storage.local.get(['crescentBlockingApplied', 'crescentBlockingReport']).then(r => r)`);

async function finish(browser, profile) {
  await browser.stop();
  const names = await auditNetLog(browser.netlog);
  await H.removeProfile(profile);
  return names;
}

// Every host name the browser asked to resolve, from its NetLog. A name the resolver rules mapped to nothing is logged as "~notfound" (the original is not kept):
// those are speculative lookups for the default search engine, which fail on this computer and never leave it; they are counted, not listed.
const allowedHosts = new Set([...AD_CANDIDATES, ...TRACKER_CANDIDATES, 'control.fixture.test', 'fixture.test', 'www.fixture.test', 'sub.fixture.test', 'other.test', 'www.co.uk', 'www.org.uk', SITE_DOMAIN,
  `www.${SITE_DOMAIN}`, '127.0.0.1', 'localhost']);
const outside = new Set();
let refusedLookups = 0;
async function auditNetLog(path) {
  let text = '';
  try { text = await readFile(path, 'utf8'); } catch { return []; }
  const names = new Set();
  for (const m of text.matchAll(/"host":"([^"]+)"/g)) {
    const name = m[1].replace(/^[a-z]+:\/\//, '').replace(/:\d+$/, '').replace(/^\[(.*)\]$/, '$1');
    if (name === '~notfound') { refusedLookups += 1; continue; }
    names.add(name);
  }
  for (const n of names) if (!allowedHosts.has(n) && !/^[0-9a-f:.]+$/.test(n)) outside.add(n);
  return [...names];
}

// One page load: what it asked for, and what the page shows.
async function load(browser, host, path, {settle = 1500} = {}) {
  const since = Date.now();
  const tab = await H.openTab(browser, 'about:blank');
  await tab.navigate(`http://${host}:${PORT}${path}`);
  await sleep(settle);
  return {tab, since};
}
const shows = (tab, id) => tab.eval(`(() => { const e = document.getElementById(${JSON.stringify(id)}); return e ? getComputedStyle(e).display : 'missing'; })()`);

// ----------------------------------------------------------------------------------------------------------------------------------- the runs

try {
  // --- 0. Which candidate hosts can reach the server at all (a name in the browser's built-in HTTPS list is upgraded and fails here): measured with blocking off.
  {
    const profile = await newProfile('baseline', {local: switchesLocal(false, false)});
    const browser = await start(profile);
    ads = AD_CANDIDATES; trackers = TRACKER_CANDIDATES;
    const {tab, since} = await load(browser, 'fixture.test', '/page.html', {settle: 2500});
    ads = AD_CANDIDATES.filter(h => myHits([h], since).length); trackers = TRACKER_CANDIDATES.filter(h => myHits([h], since).length);
    assert.ok(ads.length >= 4 && trackers.length >= 4, `with blocking off the fixture reached too few hosts: ${ads.length} ad, ${trackers.length} tracker`);
    ads = ads.slice(0, 6); trackers = trackers.slice(0, 6);
    ok('BASELINE_WITH_BLOCKING_OFF_EVERY_FIXTURE_HOST_IS_REACHED', {adHosts: ads, trackerHosts: trackers});
    await tab.close();
    await finish(browser, profile);
  }

  if (!process.env.CRESCENT_SMOKE_ONLY) {
    // --- 1. Blocking on (the defaults): rules installed, requests stopped, banner hidden, scroll lock undone.
    {
      const profile = await newProfile('on');
      const browser = await start(profile);
      const sw = await worker(browser);
      const installedMs = await waitFor(async () => (await dynamicCount(sw)) === EXPECTED_RULES && Date.now() - browser.startedAt, {timeout: 60000, what: `${EXPECTED_RULES} dynamic rules`})
        .catch(async error => { throw new Error(`${error.message}; ${await dynamicCount(sw)} installed; rules left out: ${JSON.stringify(await shortfall(sw))}`); });
      ok('RULES_REACH_A_NEW_PROFILE', {rules: EXPECTED_RULES, msFromLaunch: installedMs});
      const state = await mirror(sw);
      const {session, seq, ...told} = state;
      assert.deepEqual(told, {v: 1, adsAndTrackers: true, cookieBanners: true, sitesOff: []});
      assert.match(session, /^[0-9a-f]{16}$/, 'the run that wrote it');
      assert.ok(Number.isInteger(seq) && seq >= 1, 'the number of the write');
      ok('BROWSER_MIRRORS_ITS_PREFERENCES_INTO_THE_EXTENSION', state);
      const report = await applied(sw);
      assert.equal(report.crescentBlockingReport.ruleErrors, 0, JSON.stringify(report));
      ok('NO_RULE_WAS_REFUSED', report);
      // A pass that finds everything in place reads the installed rules back (getDynamicRules) and changes nothing: what it costs on this computer, and that it repairs nothing.
      const passes = [];
      for (let i = 0; i < 5; i++) passes.push(await sw.eval(`(async () => { const t = performance.now(); await reconcile(); return Math.round(performance.now() - t); })()`));
      const after = await applied(sw);
      assert.equal(after.crescentBlockingReport.repaired, 0, 'a pass over rules that are in place repaired something: ' + JSON.stringify(after));
      assert.equal(await dynamicCount(sw), EXPECTED_RULES);
      assert.ok(Math.max(...passes) < 3000, 'a pass that changes nothing took ' + Math.max(...passes) + ' ms');
      // A worker that wakes in the same browser session reads only its own storage (no rule): what that costs, and that it finds nothing changed.
      const light = [];
      for (let i = 0; i < 5; i++) light.push(await sw.eval(`(async () => { const t = performance.now(); const changed = await changedSinceLastPass(); return [Math.round(performance.now() - t), changed]; })()`));
      assert.ok(light.every(([ms, changed]) => changed === false && ms < 300), 'a wake\'s check: ' + JSON.stringify(light));
      ok('A_PASS_OVER_RULES_IN_PLACE_CHANGES_NOTHING_AND_COSTS', {msPerFullPass: passes, msPerWakeCheck: light.map(([ms]) => ms), report: after.crescentBlockingReport});

      let {tab, since} = await load(browser, 'fixture.test', '/page.html');
      const blocked = {ads: myHits(ads, since), trackers: myHits(trackers, since)};
      assert.deepEqual(blocked, {ads: [], trackers: []}, 'ad and tracker requests reached the server');
      assert.ok(myHits(['fixture.test'], since).some(h => h.path === '/own.js'), 'the page\'s own script must load');
      assert.ok(myHits(['control.fixture.test'], since).length > 0, 'a host not on the lists must still load');
      ok('ADS_AND_TRACKERS_ARE_STOPPED_BEFORE_THE_SERVER', {requestedByThePage: ads.length * 2 + trackers.length * 2, reachedTheServer: 0});
      assert.equal(await shows(tab, COOKIE_ID), 'none', 'the cookie banner must be hidden');
      ok('COOKIE_BANNER_IS_HIDDEN', {generic: COOKIE_ID});
      assert.equal(await shows(tab, SITE_ID), 'block', 'a selector for another site must not hide it here');
      ok('A_SELECTOR_FOR_ANOTHER_SITE_HIDES_NOTHING_HERE', {selector: SITE_ID, forSite: SITE_DOMAIN});
      await tab.close();

      ({tab, since} = await load(browser, SITE_DOMAIN, '/page.html'));
      assert.equal(await shows(tab, SITE_ID), 'none', 'the site\'s own selector must hide its banner on the site');
      ok('A_SITE_SELECTOR_HIDES_ITS_BANNER_ON_THAT_SITE', {site: SITE_DOMAIN, selector: SITE_ID});
      await tab.close();

      ({tab} = await load(browser, 'fixture.test', '/lock.html', {settle: 2000}));
      const lock = await tab.eval(`(() => { window.scrollTo(0, 500); const b = getComputedStyle(document.body);
        return {scrollY: window.scrollY, overflow: b.overflow, position: b.position, height: document.scrollingElement.scrollHeight}; })()`);
      assert.ok(lock.scrollY > 250 && lock.overflow !== 'hidden' && lock.position === 'static', JSON.stringify(lock));
      ok('A_SCROLL_LOCKED_PAGE_SCROLLS_AGAIN', lock);
      await tab.close();

      // The lock of a dialog the page opens itself, while the banner stays hidden, is not ours to undo; the lock a late banner arrives with is.
      ({tab} = await load(browser, 'fixture.test', '/modal.html', {settle: 6000}));
      const dialog = await tab.eval(`(() => ({overflow: getComputedStyle(document.body).overflow, inline: document.body.style.overflow, priority: document.body.style.getPropertyPriority('overflow'),
        banner: getComputedStyle(document.getElementById(${JSON.stringify(COOKIE_ID)})).display, dialog: !!document.getElementById('pagedialog')}))()`);
      assert.deepEqual(dialog, {overflow: 'hidden', inline: 'hidden', priority: '', banner: 'none', dialog: true}, 'the page\'s own lock must be left alone: ' + JSON.stringify(dialog));
      ok('A_DIALOG_THE_PAGE_OPENS_ITSELF_IS_NOT_UNLOCKED_WHILE_THE_BANNER_STAYS_HIDDEN', dialog);
      await tab.close();
      ({tab} = await load(browser, 'fixture.test', '/late.html', {settle: 4000}));
      const late = await tab.eval(`(() => { window.scrollTo(0, 400); return {scrollY: window.scrollY, overflow: getComputedStyle(document.body).overflow,
        banner: getComputedStyle(document.getElementById(${JSON.stringify(COOKIE_ID)})).display}; })()`);
      assert.ok(late.banner === 'none' && late.overflow !== 'hidden' && late.scrollY > 200, JSON.stringify(late));
      ok('A_BANNER_THAT_ARRIVES_LATE_WITH_ITS_LOCK_IS_HIDDEN_AND_UNLOCKED', late);
      await tab.close();
      ok('NO_NETWORK_AT_ALL_BUT_THE_FIXTURE_ON_START', await finish(browser, profile));
    }

    // --- 1b. Loading pages does not wake the service worker: a page reads its selectors from the index in chrome.storage.local, and the worker, once it has written the index and the
    // rules, goes idle and stays idle through page loads (ids and classes included: a page that changes asks nobody either). The wait is the idle time of an extension's service
    // worker (about 30 s) and some more.
    {
      const IDLE_MS = 35000;
      const profile = await newProfile('worker-sleeps');
      const browser = await start(profile);
      const sw = await worker(browser);
      const index = await waitFor(() => sw.eval(`chrome.storage.local.get('ch:i').then(r => r['ch:i'] || null)`), {timeout: 60000, what: 'the hiding index'});
      assert.equal(index.format, 'ch3');
      await waitFor(async () => (await dynamicCount(sw)) === EXPECTED_RULES, {timeout: 60000, what: `${EXPECTED_RULES} dynamic rules`});
      const stored = await sw.eval(`(async () => { const keys = (await chrome.storage.local.getKeys()).filter(k => k.startsWith('ch:')); return {keys: keys.length, bytesInUse: await chrome.storage.local.getBytesInUse(null)}; })()`);
      assert.equal(stored.keys, index.sites + index.tokens + 66, JSON.stringify([index, stored]));
      await sw.detach();
      await waitFor(async () => (await runningWorkers(browser)).length === 0, {timeout: 120000, step: 1000, what: 'the service worker to go idle after the install'});
      // From here the worker's life is watched, not sampled: a page's session (the ServiceWorker domain exists on a page's session, not on the browser's) is told every change of
      // the extension's worker version and its running status, for the whole of the page loads and the idle time. A worker that starts and stops again between two samples is seen.
      const watcher = await H.openTab(browser, 'about:blank');
      const lifecycle = [];
      const stopListening = browser.cdp.on(m => {
        if (m.sessionId !== watcher.sessionId || m.method !== 'ServiceWorker.workerVersionUpdated') return;
        for (const v of m.params.versions || []) if (String(v.scriptURL || '').startsWith(`chrome-extension://${EXT_ID}/`)) lifecycle.push({at: Date.now(), status: v.runningStatus, version: v.versionId});
      });
      await watcher.send('ServiceWorker.enable');
      await waitFor(() => lifecycle.length > 0, {timeout: 15000, what: 'the ServiceWorker domain to report the extension\'s worker (it reports every worker of the Profile when it is enabled); if it never does, this check cannot see a start'});
      assert.ok(lifecycle.every(e => e.status === 'stopped'), 'the extension\'s worker is idle when the watch begins: ' + JSON.stringify(lifecycle));
      const since = Date.now();
      const pages = [];
      for (const [host, path] of [['fixture.test', '/page.html'], [SITE_DOMAIN, '/page.html'], ['fixture.test', '/lock.html'], ['fixture.test', '/late.html'], ['other.test', '/page.html']]) {
        const {tab} = await load(browser, host, path, {settle: 2500});
        pages.push({host, path, cookieBanner: await shows(tab, COOKIE_ID)});
        await tab.close();
      }
      assert.deepEqual(pages.slice(0, 2).map(p => p.cookieBanner), ['none', 'none'], 'the banners are hidden by a page that read its selectors from storage: ' + JSON.stringify(pages));
      await sleep(IDLE_MS);
      stopListening();
      const awake = lifecycle.filter(e => e.at >= since && (e.status === 'starting' || e.status === 'running'));
      assert.deepEqual(awake, [], 'the extension\'s service worker started after the index was written and it had gone idle: ' + JSON.stringify(lifecycle));
      assert.deepEqual(await runningWorkers(browser), [], 'the service worker is running after the page loads and its idle time');
      await watcher.close();
      ok('LOADING_PAGES_DOES_NOT_WAKE_THE_SERVICE_WORKER', {pages, idleMs: IDLE_MS, lifecycleEvents: lifecycle.length, indexKeys: stored.keys, storageBytesInUse: stored.bytesInUse, index});
      await finish(browser, profile);
    }

    // --- 2. Switches off, from the preferences (the browser's mirror is what tells the extension).
    {
      const profile = await newProfile('off', {local: switchesLocal(false, false)});
      const browser = await start(profile);
      const sw = await worker(browser);
      await waitFor(async () => (await mirror(sw))?.adsAndTrackers === false, {timeout: 30000, what: 'the mirror'});
      await waitFor(async () => (await dynamicCount(sw)) === 0, {timeout: 30000, what: 'no rules'});
      let {tab, since} = await load(browser, 'fixture.test', '/page.html');
      assert.equal(myHits(ads, since).length > 0 && myHits(trackers, since).length > 0, true, 'with both switches off the ads and trackers must load');
      assert.equal(await shows(tab, COOKIE_ID), 'block', 'with the cookie switch off the banner must show');
      ok('SWITCHES_OFF_EVERYTHING_LOADS_AND_THE_BANNER_SHOWS');
      await tab.close();
      ({tab} = await load(browser, 'fixture.test', '/lock.html', {settle: 2000}));
      const lock = await tab.eval(`(() => { window.scrollTo(0, 500); return {scrollY: window.scrollY, overflow: getComputedStyle(document.body).overflow}; })()`);
      assert.ok(lock.overflow === 'hidden', JSON.stringify(lock));
      ok('SWITCH_OFF_LEAVES_THE_SCROLL_LOCK_ALONE', lock);
      await tab.close();
      await finish(browser, profile);
    }
    // one switch at a time
    for (const [name, adsOn, cookiesOn] of [['ads-only', true, false], ['cookies-only', false, true]]) {
      const profile = await newProfile(name, {local: switchesLocal(adsOn, cookiesOn)});
      const browser = await start(profile);
      const sw = await worker(browser);
      const expected = adsOn ? lists.lists.filter(l => l.name === 'ads' || l.name === 'trackers').reduce((a, l) => a + l.ruleCount, 0) : lists.lists.find(l => l.name === 'cookie-banners' && l.file.startsWith('rules-')).ruleCount;
      await waitFor(async () => (await dynamicCount(sw)) === expected, {timeout: 60000, what: `${expected} rules for ${name}`});
      const {tab, since} = await load(browser, 'fixture.test', '/page.html');
      assert.equal(myHits(ads, since).length === 0 && myHits(trackers, since).length === 0, adsOn, `${name}: ads and trackers`);
      assert.equal(await shows(tab, COOKIE_ID), cookiesOn ? 'none' : 'block', `${name}: banner`);
      ok(`ONE_SWITCH_ALONE_${name.toUpperCase().replace('-', '_')}`, {rules: expected});
      await tab.close();
      await finish(browser, profile);
    }

    // --- 3. A site turned off (a preference of the Profile): exact host, www. folded in, a subdomain and another site still blocked; another Profile unaffected.
    {
      const profile = await newProfile('site', {prefs: sitesOffPrefs(['fixture.test'])});
      await mkdir(join(profile.udd, 'Profile 2'), {recursive: true});
      await writeFile(join(profile.udd, 'Profile 2', 'Preferences'), JSON.stringify({profile: {name: 'Second'}, browser: {has_seen_welcome_page: true},
        download: {default_directory: profile.downloads, prompt_for_download: false}}));
      const browser = await start(profile);
      const sw = await worker(browser);
      await waitFor(async () => (await dynamicCount(sw)) === EXPECTED_RULES + 1, {timeout: 60000, what: 'the rules and the site rule'});
      const state = await mirror(sw);
      assert.deepEqual(state.sitesOff, ['fixture.test']);
      ok('A_SITE_IN_THE_PROFILE_LIST_REACHES_THE_EXTENSION', state);
      for (const [host, expectLoads] of [['fixture.test', true], ['www.fixture.test', true], ['sub.fixture.test', false], ['other.test', false]]) {
        const {tab, since} = await load(browser, host, '/page.html');
        const loaded = myHits(ads, since).length > 0 && myHits(trackers, since).length > 0;
        assert.equal(loaded, expectLoads, `${host}: expected ${expectLoads ? 'everything to load' : 'blocking'}, ads reached the server: ${myHits(ads, since).length}`);
        assert.equal(await shows(tab, COOKIE_ID), expectLoads ? 'block' : 'none', `${host}: banner`);
        await tab.close();
      }
      ok('A_SITE_OFF_LOADS_EVERYTHING_AND_ONLY_THAT_HOST_(WWW_FOLDED_IN)', {off: ['fixture.test', 'www.fixture.test'], stillBlocked: ['sub.fixture.test', 'other.test']});
      await browser.stop();
      await auditNetLog(browser.netlog);
      // restart: the list is still there
      const again = await start(profile);
      const sw2 = await worker(again);
      await waitFor(async () => (await dynamicCount(sw2)) === EXPECTED_RULES + 1, {timeout: 60000, what: 'the site rule after a restart'});
      const {tab, since} = await load(again, 'fixture.test', '/page.html');
      assert.ok(myHits(ads, since).length > 0, 'the site must stay off after a restart');
      await tab.close();
      ok('A_SITE_OFF_STAYS_OFF_AFTER_A_RESTART');
      await again.stop();
      await auditNetLog(again.netlog);
      // the other Profile of the same browser data folder
      const second = await H.launch(profile, {resolver: resolver(PORT), extraArgs: ['--profile-directory=Profile 2', '--force-renderer-accessibility'], url: 'about:blank'});
      const sw3 = await worker(second);
      await waitFor(async () => (await dynamicCount(sw3)) === EXPECTED_RULES, {timeout: 60000, what: 'rules in the other Profile'});
      assert.deepEqual((await mirror(sw3)).sitesOff, []);
      const other = await load(second, 'fixture.test', '/page.html');
      assert.equal(myHits(ads, other.since).length, 0, 'the other Profile must keep blocking where the first has the site off');
      ok('ANOTHER_PROFILE_IS_UNAFFECTED', {profile: 'Profile 2'});
      await other.tab.close();
      await second.stop();
      await auditNetLog(second.netlog);
      await H.removeProfile(profile);
    }

    // --- 4. A blocker the person installed keeps its rules next to ours.
    {
      const profile = await newProfile('own');
      const browser = await start(profile);
      const sw = await worker(browser);
      await waitFor(async () => (await dynamicCount(sw)) === EXPECTED_RULES, {timeout: 60000, what: 'our rules'});
      const dir = join(work, 'heavy');
      await H.run(process.env.PYTHON || 'python3', ['-I', join(root, 'research/content-blocking/dnr-measurement/make_extension.py'), dir, '--name', 'heavy',
        ...Array.from({length: 34}, (_, i) => ['--ruleset', `list${i + 1}:10000${i < 8 ? '' : ':off'}`]).flat()]);
      const {id} = await H.loadUnpacked(browser, dir);
      const page = await H.extensionPage(browser, id);
      const reached = await page.eval(`(async () => {
        const d = chrome.declarativeNetRequest;
        let enabled = 8, refused = null;
        for (let i = 9; i <= 34; i++) {
          try { await d.updateEnabledRulesets({enableRulesetIds: ['list' + i]}); enabled++; } catch (e) { refused = e.message; break; }
        }
        return {enabled, refused, free: await d.getAvailableStaticRuleCount(), now: (await d.getEnabledRulesets()).length};
      })()`);
      assert.equal(reached.enabled, 33, `the person's blocker must reach 330,000 rules (33 rulesets): ${JSON.stringify(reached)}`);
      assert.match(String(reached.refused), /rule count limit/);
      ok('A_PERSONS_OWN_BLOCKER_KEEPS_ITS_330000_RULES_NEXT_TO_OURS', reached);
      const {tab, since} = await load(browser, 'fixture.test', '/page.html');
      assert.equal(myHits(ads, since).length + myHits(trackers, since).length, 0, 'ours must still block with the other blocker at its ceiling');
      assert.equal(await dynamicCount(sw), EXPECTED_RULES, 'our rules must be whole');
      ok('OURS_STILL_WORKS_WITH_THE_OTHER_AT_ITS_CEILING');
      await tab.close(); await page.close();
      await finish(browser, profile);
    }

    // --- 5. No request before the rules are ready, on a later start (the rules are loaded with the extension).
    {
      const profile = await newProfile('restart');
      let browser = await start(profile);
      let sw = await worker(browser);
      await waitFor(async () => (await dynamicCount(sw)) === EXPECTED_RULES, {timeout: 60000, what: 'our rules'});
      await browser.stop();
      const since = Date.now();
      browser = await H.launch(profile, {resolver: resolver(PORT), extraArgs: ['--force-renderer-accessibility'], url: `http://fixture.test:${PORT}/page.html`});
      await sleep(3000);
      assert.equal(myHits(ads, since).length + myHits(trackers, since).length, 0, 'the page the browser was started with must already be covered');
      assert.ok(myHits(['fixture.test'], since).some(h => h.path === '/own.js'));
      ok('A_LATER_START_COVERS_THE_FIRST_PAGE_BEFORE_ITS_FIRST_REQUEST');
      await finish(browser, profile);
    }

  }

  // --- 6. Turning blocking back on for a site: the page's reload must wait for the extension to say the exception is gone (R1 of the second review). The fixture page asks for
  // ads and trackers on load; the site is off in the Profile; the "toggle blocking on this site" command (bound to a spare chord in the test Profile, sent over the loopback
  // debugger) turns it on, and the reload it causes must not reach one of them. Run by itself against a scratch copy with the extension changed (CRESCENT_SMOKE_ONLY=toggle):
  // CRESCENT_SMOKE_EXPECT_RELOAD=0 is a copy whose worker never acknowledges, where the page must not be reloaded at all; CRESCENT_SMOKE_SLOW_MS says how long the copy's worker holds
  // every rule change (the reload must still wait for it).
  const MODE = process.env.CRESCENT_SMOKE_MODE || 'single';       // single (the above), quick (off, on, off, on in quick succession), away (navigate before the acknowledgment), slowb (navigate to a slow page)
  if (MODE === 'single') {
    const expectReload = process.env.CRESCENT_SMOKE_EXPECT_RELOAD !== '0';
    const bindings = {[String(2183)]: {key: 120, modifiers: 2 | 4, priority: 'browser'}};      // F9 with Ctrl and Shift (the Profile saves the Windows key code)
    const profile = await newProfile('toggle', {local: {crescent: {shortcut_overrides: {version: 2, bindings}}}, prefs: sitesOffPrefs(['fixture.test'])});
    const browser = await start(profile);
    const sw = await worker(browser);
    await waitFor(async () => (await dynamicCount(sw)) === EXPECTED_RULES + 1, {timeout: 90000, what: 'the rules and the exception of the site'});
    const tab = await H.openTab(browser, 'about:blank');
    const pageHits = since => hits.filter(h => h.at >= since && h.host === 'fixture.test' && h.path === '/page.html').length;
    const press = async () => {
      for (const type of ['rawKeyDown', 'keyUp'])
        await browser.cdp.send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode: 120, nativeVirtualKeyCode: 101, key: 'F9', code: 'F9'}, tab.sessionId);
    };
    let since = Date.now();
    await tab.navigate(`http://fixture.test:${PORT}/page.html`);
    await sleep(2500);
    assert.ok(myHits(ads, since).length > 0 && myHits(trackers, since).length > 0, 'with the site off its ads and trackers load');
    // blocking back on: the command writes the preference, the mirror tells the extension, the extension answers, the page is reloaded
    since = Date.now();
    await press();
    const reloaded = await waitFor(async () => pageHits(since) > 0 && Date.now() - since, {timeout: expectReload ? 20000 : 7000, what: 'the reload'}).catch(() => null);
    await sleep(2500);
    if (expectReload) {
      assert.ok(reloaded, 'the page was not reloaded after blocking was turned back on');
      // the bound of the production gate is 3 s (kReloadWaitMs); a reload later than that, with the poll and the load, means the gate did not hold it
      assert.ok(reloaded <= 4500, `the page was reloaded ${reloaded} ms after the command: later than the bound of 3 s allows`);
      assert.equal(myHits(ads, since).length + myHits(trackers, since).length, 0, 'the reload reached an ad or a tracker: it met the exception that was still installed');
      const [stateNow, ack] = [await mirror(sw), await sw.eval(`chrome.storage.local.get('crescentBlockingAck').then(r => r.crescentBlockingAck)`)];
      assert.deepEqual({session: ack.session, seq: ack.seq}, {session: stateNow.session, seq: stateNow.seq}, 'the extension acknowledged the change it applied');
      assert.deepEqual(stateNow.sitesOff, []);
      ok('R1_BLOCKING_BACK_ON_FOR_A_SITE_RELOADS_THE_PAGE_AFTER_THE_EXCEPTION_IS_GONE_AND_THE_RELOAD_REACHES_NO_TRACKER', {msFromCommandToReload: reloaded, slowMs: process.env.CRESCENT_SMOKE_SLOW_MS || 0, ack});
      // and off again: the page is reloaded and its ads and trackers load, so the command works both ways
      since = Date.now();
      await press();
      await waitFor(async () => pageHits(since) > 0, {timeout: 20000, what: 'the reload after turning blocking off'});
      await sleep(2500);
      assert.ok(myHits(ads, since).length > 0 && myHits(trackers, since).length > 0, 'with the site off again its ads and trackers load');
      ok('R1_AND_OFF_AGAIN_THE_PAGE_LOADS_EVERYTHING');
    } else {
      assert.equal(reloaded, null, 'the page was reloaded although the extension never acknowledged');
      assert.equal(myHits(ads, since).length + myHits(trackers, since).length, 0, 'the page was left as it was shown');
      // the toggle did happen (a disconnected command would pass the two checks above): the preference changed, the extension was told, and the exception is gone from the rules
      assert.deepEqual((await mirror(sw)).sitesOff, [], 'the list of sites must be empty: blocking was turned back on');
      assert.equal(await dynamicCount(sw), EXPECTED_RULES, 'the exception must be gone from the rules (only the lists remain)');
      ok('R1_WITHOUT_AN_ACKNOWLEDGMENT_THE_PAGE_IS_NOT_RELOADED_AND_IS_LEFT_AS_IT_WAS_SHOWN', {waitedMs: 7000, rulesAfter: await dynamicCount(sw), preferenceChanged: true});
    }
    await tab.close();
    await finish(browser, profile);
  }

  if (MODE === 'slowb') {
    // The page is left for a slow one: the navigation to it has started and is pending (the response is held 3 s) when the extension's acknowledgment arrives, about 200 ms after
    // the command. The page that is left still matches the document the request was made on, so a Reload() would discard the pending navigation and reload it: it must not.
    const bindings = {[String(2183)]: {key: 120, modifiers: 2 | 4, priority: 'browser'}};
    const profile = await newProfile('slowb', {local: {crescent: {shortcut_overrides: {version: 2, bindings}}}, prefs: sitesOffPrefs(['fixture.test'])});
    const browser = await start(profile);
    const sw = await worker(browser);
    await waitFor(async () => (await dynamicCount(sw)) === EXPECTED_RULES + 1, {timeout: 90000, what: 'the rules and the exception of the site'});
    const tab = await H.openTab(browser, 'about:blank');
    const count = (since, path) => hits.filter(h => h.at >= since && h.host === 'fixture.test' && h.path === path).length;
    await tab.navigate(`http://fixture.test:${PORT}/page.html`);
    await sleep(2500);
    const since = Date.now();
    for (const type of ['rawKeyDown', 'keyUp'])
      await browser.cdp.send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode: 120, nativeVirtualKeyCode: 101, key: 'F9', code: 'F9'}, tab.sessionId);
    await sleep(30);
    await tab.navigate(`http://fixture.test:${PORT}/slow.html`, {wait: false});          // pending for 3 s
    await sleep(8000);
    const where = await tab.eval(`({href: location.href, title: document.title})`);
    assert.deepEqual(where, {href: `http://fixture.test:${PORT}/slow.html`, title: 'slow'}, 'the page navigated to must be the one on show: ' + JSON.stringify(where));
    assert.equal(count(since, '/slow.html'), 1, 'the slow page must be requested once: a reload of the page that was left would have discarded it');
    assert.equal(count(since, '/page.html'), 0, 'the page that was left must not be reloaded');
    assert.deepEqual((await mirror(sw)).sitesOff, [], 'blocking is on for the site (the command was not lost)');
    ok('B2_A_SLOW_PAGE_NAVIGATED_TO_BEFORE_THE_ACKNOWLEDGMENT_LOADS_ONCE_AND_THE_PAGE_LEFT_IS_NOT_RELOADED', {slowPageRequests: count(since, '/slow.html'), leftPageReloads: count(since, '/page.html')});
    await tab.close();
    await finish(browser, profile);
  }

  if (MODE === 'quick' || MODE === 'away') {
    const bindings = {[String(2183)]: {key: 120, modifiers: 2 | 4, priority: 'browser'}};
    const away = MODE === 'away';
    // 'quick': blocking is on; off, on, off, on in quick succession (150 ms apart, all before the extension has acknowledged the first) must give exactly one reload, at the end, and
    // the page must reach no ad or tracker. 'away': the site is off; blocking is turned on and the tab goes to another page of the site before the extension answers: no reload.
    const profile = await newProfile(MODE, {local: {crescent: {shortcut_overrides: {version: 2, bindings}}}, prefs: away ? sitesOffPrefs(['fixture.test']) : {}});
    const browser = await start(profile);
    const sw = await worker(browser);
    await waitFor(async () => (await dynamicCount(sw)) === EXPECTED_RULES + (away ? 1 : 0), {timeout: 90000, what: 'the rules'});
    const tab = await H.openTab(browser, 'about:blank');
    const pageHits = (since, path = '/page.html') => hits.filter(h => h.at >= since && h.host === 'fixture.test' && h.path === path).length;
    const press = async () => {
      for (const type of ['rawKeyDown', 'keyUp'])
        await browser.cdp.send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode: 120, nativeVirtualKeyCode: 101, key: 'F9', code: 'F9'}, tab.sessionId);
    };
    await tab.navigate(`http://fixture.test:${PORT}/page.html`);
    await sleep(2500);
    const seqBefore = (await mirror(sw)).seq;
    const since = Date.now();
    if (away) {
      await press();
      await sleep(250);
      await tab.navigate(`http://fixture.test:${PORT}/other.html`);                     // the document is another one before the extension has answered
      await sleep(7000);
      assert.equal(pageHits(since, '/other.html'), 1, 'the page it went to must be loaded once: a reload of it means the request outlived the document it was made for');
      assert.equal(pageHits(since), 0, 'the page that was left must not be reloaded');
      assert.equal(myHits(ads, since).length + myHits(trackers, since).length, 0);
      assert.deepEqual((await mirror(sw)).sitesOff, [], 'blocking is on for the site (the command was not lost)');
      ok('R1_NAVIGATING_AWAY_BEFORE_THE_ACKNOWLEDGMENT_RELOADS_NOTHING', {slowMs: process.env.CRESCENT_SMOKE_SLOW_MS || 0, otherPageLoads: pageHits(since, '/other.html')});
    } else {
      // off, on, off, on. The reload of a state is correct once its change is acknowledged (a page turned off and left a moment is reloaded as it was turned): "exactly one reload at the
      // end" holds when the four presses come before the first acknowledgment, which is how fast they must be on a copy whose extension answers in about 200 ms.
      const gap = Number(process.env.CRESCENT_SMOKE_QUICK_MS || 150);
      for (let i = 0; i < 4; i++) { await press(); await sleep(gap); }
      await sleep(9000);
      const state = await mirror(sw);
      assert.ok(state.seq - seqBefore >= 4, `all four presses must have been written (${state.seq - seqBefore})`);
      assert.deepEqual(state.sitesOff, [], 'the last press turned blocking on');
      assert.equal(await dynamicCount(sw), EXPECTED_RULES, 'and the exception is gone from the rules');
      assert.equal(myHits(ads, since).length + myHits(trackers, since).length, 0, 'a reload reached an ad or a tracker: a request outlived a newer toggle, or ran before the last change took effect');
      assert.equal(pageHits(since), 1, `exactly one reload, at the end (${pageHits(since)})`);
      ok('R1_OFF_ON_OFF_ON_IN_QUICK_SUCCESSION_RELOADS_ONCE_AT_THE_END_AND_REACHES_NO_TRACKER', {slowMs: process.env.CRESCENT_SMOKE_SLOW_MS || 0, writes: state.seq - seqBefore});
    }
    await tab.close();
    await finish(browser, profile);
  }

  // --- 7. Clearing browsing data from the browser's own Settings page (`clearBrowsingData`, the message that page sends): which clears empty the list of sites. Settings gives
  // history alone an origin mask of 0 and cookies and site data the unprotected-web bit; a clear of the last day, or of cached files, keeps the list.
  if (!process.env.CRESCENT_SMOKE_ONLY) {
    const bindings = {[String(2183)]: {key: 120, modifiers: 2 | 4, priority: 'browser'}};
    const profile = await newProfile('clear', {local: {crescent: {shortcut_overrides: {version: 2, bindings}}}});
    const browser = await start(profile);
    const sw = await worker(browser);
    await waitFor(async () => (await dynamicCount(sw)) === EXPECTED_RULES, {timeout: 90000, what: 'the rules'});
    const tab = await H.openTab(browser, 'about:blank');
    await tab.navigate(`http://fixture.test:${PORT}/page.html`);
    await sleep(1500);
    const settings = await H.openTab(browser, 'chrome://settings/clearBrowserData');
    await sleep(2500);
    const listNow = async () => (await mirror(sw)).sitesOff;
    const turnOff = async () => {
      if ((await listNow()).length === 1) return;        // already in the list: the command would take it out
      await browser.cdp.send('Target.activateTarget', {targetId: tab.targetId});      // the command acts on the active page, not on the Settings page
      await sleep(500);
      for (const type of ['rawKeyDown', 'keyUp'])
        await browser.cdp.send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode: 120, nativeVirtualKeyCode: 101, key: 'F9', code: 'F9'}, tab.sessionId);
      await waitFor(async () => (await listNow()).length === 1, {timeout: 20000, what: 'the site in the list'});
      await sleep(1500);
    };
    const clear = async (types, period) => {
      await settings.eval(`chrome.send('clearBrowsingData', ['cb${Date.now()}', ${JSON.stringify(types)}, ${period}]); 'sent'`);
      await sleep(3000);
    };
    const HISTORY = 'browser.clear_data.browsing_history', CACHE = 'browser.clear_data.cache', COOKIES = 'browser.clear_data.cookies';
    const results = {};
    for (const [name, types, period, empties] of [['history for the last day', [HISTORY], 1, false], ['cached files for all time', [CACHE], 4, false],
        ['history for all time (origin mask 0)', [HISTORY], 4, true], ['cookies and site data for all time (origin mask 1)', [COOKIES], 4, true]]) {
      await turnOff();
      assert.deepEqual(await listNow(), ['fixture.test'], 'the site is in the list before: ' + name);
      await clear(types, period);
      const after = await listNow();
      results[name] = after;
      assert.deepEqual(after, empties ? [] : ['fixture.test'], `${name}: the list ${empties ? 'must be emptied' : 'must stay'}`);
    }
    ok('CLEARING_HISTORY_OR_SITE_DATA_FOR_ALL_TIME_EMPTIES_THE_LIST_AND_A_DAY_OR_THE_CACHE_DOES_NOT', results);
    await settings.close(); await tab.close();
    await finish(browser, profile);
  }

  // --- 8. The list follows the data, not one entry point (A1 of the third review). Site Settings clears each site's data and each site group separately ("Delete all data" sends
  // the group message for every group on its page), and an extension with the history permission deletes history by itself.
  if (!process.env.CRESCENT_SMOKE_ONLY) {
    {
      // Real site data, real keys: www.co.uk and www.org.uk are registries' own www hosts (co.uk and org.uk are public suffixes, like co.uk and org.uk of the review, which are HSTS-preloaded and so cannot be
      // served over http here), which Site Settings groups as `www.co.uk` and `www.org.uk`, while Crescent keeps the exception of a visit to www.co.uk as `co.uk` (no leading www.). Both names are mapped to the loopback fixture. Each origin writes a
      // cookie and a localStorage entry; the command turns blocking off on it (so the key is made by the browser, not by this script); then Site Settings clears the group.
      const bindings = {[String(2183)]: {key: 120, modifiers: 2 | 4, priority: 'browser'}};
      const profile = await newProfile('site-data', {local: {crescent: {shortcut_overrides: {version: 2, bindings}}}, prefs: sitesOffPrefs(['keep.test', 'other.test', 'sub.fixture.test'])});
      const browser = await start(profile);
      const sw = await worker(browser);
      const listNow = async () => (await mirror(sw)).sitesOff;
      await waitFor(async () => (await listNow()).length === 3, {timeout: 60000, what: 'the list of three sites in the extension'});
      const tab = await H.openTab(browser, 'about:blank');
      const press = async () => {
        await browser.cdp.send('Target.activateTarget', {targetId: tab.targetId});
        await sleep(400);
        for (const type of ['rawKeyDown', 'keyUp'])
          await browser.cdp.send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode: 120, nativeVirtualKeyCode: 101, key: 'F9', code: 'F9'}, tab.sessionId);
      };
      const dataOf = async host => {
        await tab.navigate(`http://${host}:${PORT}/read.html`);
        return tab.eval(`({cookie: document.cookie, local: localStorage.getItem('crescent_fixture')})`);
      };
      const turnOffOn = async host => {
        await tab.navigate(`http://${host}:${PORT}/data.html`);
        await sleep(800);
        const before = await listNow();
        await press();
        await waitFor(async () => (await listNow()).length === before.length + 1, {timeout: 20000, what: `the key of ${host} in the list`});
        await sleep(1500);
      };
      await turnOffOn('www.co.uk');
      await turnOffOn('www.org.uk');
      await turnOffOn('fixture.test');
      assert.deepEqual(await listNow(), ['co.uk', 'fixture.test', 'keep.test', 'org.uk', 'other.test', 'sub.fixture.test'], 'the browser made the keys without www.: co.uk and org.uk');
      for (const host of ['www.co.uk', 'www.org.uk', 'fixture.test']) {
        const data = await dataOf(host);
        assert.deepEqual(data, {cookie: 'crescent_fixture=1', local: '1'}, `${host} has its data before the clear: ` + JSON.stringify(data));
      }
      await browser.cdp.send('Target.activateTarget', {targetId: tab.targetId});
      const settings = await H.openTab(browser, 'chrome://settings/content/all');
      await sleep(4000);                                                                  // the page builds its list of sites, which the group clear reads
      const send = (message, ...args) => settings.eval(`chrome.send(${JSON.stringify(message)}, ${JSON.stringify(args)}); 'sent'`);
      const expectList = async (expected, what) => {
        await waitFor(async () => JSON.stringify(await listNow()) === JSON.stringify(expected), {timeout: 20000, what}).catch(async () => { throw new Error(`${what}: the list is ${JSON.stringify(await listNow())}, expected ${JSON.stringify(expected)}`); });
      };
      // the group of a www host of a registry: its data goes and so does the exception stored without www.
      await send('clearSiteGroupDataAndCookies', 'etld:www.co.uk');
      await expectList(['fixture.test', 'keep.test', 'org.uk', 'other.test', 'sub.fixture.test'], 'the group www.co.uk removes the key co.uk');
      await sleep(1500);
      assert.deepEqual(await dataOf('www.co.uk'), {cookie: '', local: null}, 'the data of www.co.uk must be gone with the exception');
      assert.deepEqual(await dataOf('www.org.uk'), {cookie: 'crescent_fixture=1', local: '1'}, 'the data of another group must stay');
      assert.deepEqual(await dataOf('fixture.test'), {cookie: 'crescent_fixture=1', local: '1'}, 'and so must the data of fixture.test');
      // "Delete all data": one message for each group the page lists
      await send('clearSiteGroupDataAndCookies', 'etld:www.org.uk');
      await send('clearSiteGroupDataAndCookies', 'etld:fixture.test');
      await expectList(['keep.test', 'other.test', 'sub.fixture.test'].filter(h => !h.endsWith('fixture.test')), 'the groups www.org.uk and fixture.test remove org.uk, fixture.test and sub.fixture.test');
      await sleep(1500);
      assert.deepEqual(await dataOf('www.org.uk'), {cookie: '', local: null}, 'the data of www.org.uk must be gone');
      assert.deepEqual(await dataOf('fixture.test'), {cookie: '', local: null}, 'the data of fixture.test must be gone');
      // one site's data (its details page)
      await send('clearUnpartitionedUsage', 'http://other.test');
      await expectList(['keep.test'], 'one site\'s data cleared removes that host only');
      ok('SITE_SETTINGS_DELETING_A_GROUPS_OR_A_SITES_DATA_DELETES_IT_AND_TAKES_THE_HOSTS_OUT_OF_THE_LIST_INCLUDING_WWW_HOSTS_OF_A_REGISTRY',
        {registryGroups: ['www.co.uk', 'www.org.uk'], keys: ['co.uk', 'org.uk'], dataChecked: 'cookie and localStorage gone, other groups untouched', untouched: 'keep.test (a host of no group that was cleared)'});
      await settings.close(); await tab.close();
      await finish(browser, profile);
    }
    {
      // an extension with the history permission: the history service deletes history without going through the Clear Browsing Data dialog
      const profile = await newProfile('history-data', {prefs: sitesOffPrefs(['fixture.test', 'other.test'])});
      const browser = await start(profile);
      const sw = await worker(browser);
      const listNow = async () => (await mirror(sw)).sitesOff;
      await waitFor(async () => (await listNow()).length === 2, {timeout: 60000, what: 'the list of two sites in the extension'});
      const dir = join(work, 'history-scratch');
      await mkdir(dir, {recursive: true});
      await writeFile(join(dir, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'History scratch', version: '1.0', permissions: ['history']}));
      await writeFile(join(dir, 'probe.html'), '<!doctype html><title>history scratch</title><p>scratch</p>');
      const {id} = await H.loadUnpacked(browser, dir);
      const page = await H.openTab(browser, `chrome-extension://${id}/probe.html`);
      await waitFor(() => page.eval(`typeof chrome !== 'undefined' && !!chrome.history`), {what: 'the scratch extension\'s history API'});
      const visit = await H.openTab(browser, `http://fixture.test:${PORT}/other.html`);          // some history to delete
      await sleep(1500);
      await page.eval(`chrome.history.deleteRange({startTime: Date.now() - 3600000, endTime: Date.now() + 1000}).then(() => 'done')`);
      await sleep(2500);
      assert.deepEqual(await listNow(), ['fixture.test', 'other.test'], 'deleting the last hour of history keeps the list');
      // a page of its own: the range above already removed the first visit
      const second = await H.openTab(browser, `http://fixture.test:${PORT}/read.html`);
      await sleep(1500);
      const found = await page.eval(`chrome.history.search({text: '', startTime: 0, maxResults: 50}).then(items => items.map(i => i.url).filter(u => u.endsWith('/read.html')))`);
      assert.equal(found.length, 1, 'the page to delete must be in the history first: ' + JSON.stringify(found));
      await page.eval(`chrome.history.deleteUrl({url: ${JSON.stringify(`http://fixture.test:${PORT}/read.html`)}}).then(() => 'done')`);
      await sleep(2500);
      assert.equal((await page.eval(`chrome.history.search({text: '', startTime: 0, maxResults: 50}).then(items => items.filter(i => i.url.endsWith('/read.html')).length)`)), 0, 'and gone from it after deleteUrl');
      await second.close();
      assert.deepEqual(await listNow(), ['fixture.test', 'other.test'], 'deleting one page keeps the list');
      await page.eval(`chrome.history.deleteAll().then(() => 'done')`);
      await waitFor(async () => (await listNow()).length === 0, {timeout: 15000, what: 'the list emptied by chrome.history.deleteAll()'});
      ok('CHROME_HISTORY_DELETEALL_EMPTIES_THE_LIST_AND_A_RANGE_OR_A_PAGE_DOES_NOT', {extensionPermission: 'history'});
      await visit.close(); await page.close();
      await finish(browser, profile);
    }
  }

  assert.deepEqual([...outside], [], 'the browser asked to resolve a host outside the fixture: ' + [...outside].join(', '));
  ok('THE_BROWSER_NEVER_ASKED_FOR_A_HOST_OUTSIDE_THE_FIXTURE', {outside: [...outside], lookupsTheResolverRefused: refusedLookups});
  await writeFile(reportPath, JSON.stringify({pass: true, date: new Date().toISOString(), app, expectedRules: EXPECTED_RULES, extensionVersion: EXTENSION.version, checks, scenarios,
    scope: 'Headless macOS test copy, synthetic Profiles, a loopback fixture server; ad and tracker hosts are real names from the lists mapped to loopback. Not tested: a real ad server, ' +
      'video ads, the Settings page and the shield (see the live checks), a private window.'}, null, 2) + '\n');
  console.log(checks.join('\n'));
} catch (error) {
  await writeFile(reportPath, JSON.stringify({pass: false, date: new Date().toISOString(), checks, error: String(error.stack || error), scenarios}, null, 2) + '\n').catch(() => {});
  throw error;
} finally {
  pageServer.closeAllConnections?.();
  pageServer.close();
  await rm(work, {recursive: true, force: true, maxRetries: 3}).catch(() => {});
}
