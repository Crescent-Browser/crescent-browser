// Copyright 2026 Crescent Authors. MIT License.
// Step 1a: does declarativeNetRequest block on this build? First a small fixture extension whose every rule has a known
// answer, then uBlock Origin Lite against real ad and tracker addresses, all of which resolve to a loopback server. The pass
// signal is the server's request log together with Chromium's own network error for each request.
//
//   node step1_dnr.mjs <unpacked uBlock Origin Lite folder>
import {mkdir, readFile, writeFile} from 'node:fs/promises';
import {join, resolve} from 'node:path';
import {config, createProfile, startServer, resolverRules, launch, openTab, loadUnpacked, extensionPage, dnrState,
  removeProfile, auditNetlog, save, log, sleep, waitFor} from './harness.mjs';

const ubol = resolve(process.argv[2]);

// ------------------------------------------------------------------------------------------------ test page and fixtures

// Each case: id, how the page asks for it, the address, and (for the fixture) whether the rules should block it.
const FIXTURE_CASES = [
  {id: 'script-ads', kind: 'script', url: 'http://ads.test/ad.js', blocked: true},
  {id: 'image-ads', kind: 'image', url: 'http://ads.test/banner.gif', blocked: true},
  {id: 'frame-ads', kind: 'frame', url: 'http://ads.test/frame.html', blocked: true},
  {id: 'fetch-tracker', kind: 'fetch', url: 'http://tracker.test/collect', blocked: true},
  {id: 'beacon-tracker', kind: 'beacon', url: 'http://tracker.test/beacon', blocked: true},
  {id: 'css-ads', kind: 'css', url: 'http://ads.test/style.css', blocked: false, why: 'the rule names script, image and sub_frame only'},
  {id: 'allow-exception', kind: 'script', url: 'http://ads.test/allowed/ok.js', blocked: false, why: 'allow rule with higher priority'},
  {id: 'first-party', kind: 'script', url: 'http://page.test/third-only.js', blocked: false, why: 'thirdParty rule, first-party request'},
  {id: 'third-party', kind: 'script', url: 'http://cdn.test/third-only.js', blocked: true},
  {id: 'initiator-yes', kind: 'script', url: 'http://cdn.test/from-page.js', blocked: true},
  {id: 'dynamic', kind: 'script', url: 'http://cdn.test/dynamic.js', blocked: true},
  {id: 'session', kind: 'script', url: 'http://cdn.test/session.js', blocked: true},
  {id: 'regex', kind: 'script', url: 'http://cdn.test/re-12345.js', blocked: true},
  {id: 'control-script', kind: 'script', url: 'http://cdn.test/lib.js', blocked: false},
  {id: 'control-image', kind: 'image', url: 'http://cdn.test/logo.gif', blocked: false},
];

const FIXTURE_RULES = [
  {id: 1, priority: 1, action: {type: 'block'}, condition: {urlFilter: '||ads.test^', resourceTypes: ['script', 'image', 'sub_frame']}},
  {id: 2, priority: 1, action: {type: 'block'}, condition: {urlFilter: '||tracker.test^', resourceTypes: ['xmlhttprequest', 'ping']}},
  {id: 3, priority: 2, action: {type: 'allow'}, condition: {urlFilter: '||ads.test/allowed/'}},
  {id: 4, priority: 1, action: {type: 'block'}, condition: {urlFilter: '/third-only.js', domainType: 'thirdParty'}},
  {id: 5, priority: 1, action: {type: 'block'}, condition: {urlFilter: '/from-page.js', initiatorDomains: ['page.test']}},
  {id: 6, priority: 1, action: {type: 'block'}, condition: {regexFilter: '/re-[0-9]+\\.js$'}},
];

// Real ad and tracker addresses that the lists uBlock Origin Lite turns on by default name; none of them is contacted, they
// resolve to the loopback server.
const REAL_CASES = [
  ['script', 'http://pagead2.googlesyndication.com/pagead/js/adsbygoogle.js'],
  ['script', 'http://securepubads.g.doubleclick.net/tag/js/gpt.js'],
  ['image', 'http://googleads.g.doubleclick.net/pagead/viewthroughconversion/1/?x=1'],
  ['script', 'http://www.google-analytics.com/analytics.js'],
  ['script', 'http://www.googletagmanager.com/gtm.js?id=GTM-TEST'],
  ['script', 'http://connect.facebook.net/en_US/fbevents.js'],
  ['script', 'http://sb.scorecardresearch.com/beacon.js'],
  ['script', 'http://cdn.taboola.com/libtrc/test/loader.js'],
  ['script', 'http://widgets.outbrain.com/outbrain.js'],
  ['script', 'http://static.criteo.net/js/ld/ld.js'],
  ['image', 'http://pixel.quantserve.com/pixel/p-test.gif'],
  ['script', 'http://c.amazon-adsystem.com/aax2/apstag.js'],
  ['script', 'http://cdn.adnxs.com/ast/ast.js'],
  ['fetch', 'http://bat.bing.com/action/0?ti=1'],
  ['frame', 'http://ads.pubmatic.com/AdServer/js/showad.js'],
  ['script', 'http://static.hotjar.com/c/hotjar-1.js'],
].map(([kind, url], i) => ({id: `real-${i + 1}`, kind, url}));

const REAL_CONTROLS = [
  {id: 'control-script', kind: 'script', url: 'http://cdn.example.test/lib.js'},
  {id: 'control-image', kind: 'image', url: 'http://img.example.test/photo.gif'},
  {id: 'control-fetch', kind: 'fetch', url: 'http://api.example.test/data'},
  {id: 'control-own-script', kind: 'script', url: 'http://page.test/app.js'},
];

function testPage(cases) {
  return `<!doctype html><title>dnr test page</title><body><script>
  const cases = ${JSON.stringify(cases.map(({id, kind, url}) => ({id, kind, url})))};
  const one = c => new Promise(done => {
    const finish = result => { clearTimeout(t); done([c.id, result]); };
    const t = setTimeout(() => finish('timeout'), 8000);
    if (c.kind === 'fetch') fetch(c.url, {mode: 'no-cors'}).then(() => finish('loaded'), () => finish('error'));
    else if (c.kind === 'beacon') { navigator.sendBeacon(c.url, 'x'); setTimeout(() => finish('sent'), 1500); }
    else {
      const el = document.createElement({script: 'script', image: 'img', frame: 'iframe', css: 'link'}[c.kind]);
      el.onload = () => finish('loaded'); el.onerror = () => finish('error');
      if (c.kind === 'css') { el.rel = 'stylesheet'; el.href = c.url; document.head.append(el); }
      else { el.src = c.url; document.body.append(el); }
    }
  });
  window.done = Promise.all(cases.map(one)).then(Object.fromEntries);
  </script>`;
}

// ------------------------------------------------------------------------------------------------------------------ runs

const allCases = {fixture: FIXTURE_CASES, real: [...REAL_CASES, ...REAL_CONTROLS]};
const server = await startServer((host, url) => {
  if (host === 'page.test' && url.pathname.startsWith('/test-'))
    return {type: 'text/html', body: testPage(allCases[url.pathname.slice(6).replace('.html', '')])};
  return null;
});
const resolver = resolverRules({port: server.port, testHosts: ['*.test', ...new Set(REAL_CASES.map(c => new URL(c.url).hostname))]});

// The fixture extension
const fixtureDir = join(config().work, 'ext', 'fixture-dnr');
await mkdir(fixtureDir, {recursive: true});
await writeFile(join(fixtureDir, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'DNR fixture', version: '1.0',
  permissions: ['declarativeNetRequest', 'declarativeNetRequestFeedback'], host_permissions: ['<all_urls>'],
  declarative_net_request: {rule_resources: [{id: 'fixture', enabled: true, path: 'rules.json'}]}}));
await writeFile(join(fixtureDir, 'rules.json'), JSON.stringify(FIXTURE_RULES));
await writeFile(join(fixtureDir, 'probe.html'), '<!doctype html><title>probe</title>');

async function visit(browser, set) {
  const tab = await openTab(browser, 'about:blank', {network: true});
  const mark = server.hits.length;
  await tab.navigate(`http://page.test/test-${set}.html`);
  const results = await tab.eval('window.done', {timeout: 30000});
  await sleep(1500);   // beacons and late requests reach the log
  const out = {};
  for (const c of allCases[set]) {
    const u = new URL(c.url);
    const reached = server.hits.slice(mark).some(h => h.host === u.hostname && h.path === u.pathname);
    const net = [...tab.requests.values()].find(r => r.url === c.url);
    const redirected = net?.redirects?.find(u => u.startsWith('chrome-extension://'));
    out[c.id] = {url: c.url, kind: c.kind, page: results[c.id], serverReached: reached, networkError: net?.failed ?? null,
      blockedByClient: net?.failed === 'net::ERR_BLOCKED_BY_CLIENT',
      redirectedToExtension: redirected ? redirected.replace(/^chrome-extension:\/\/[a-p]{32}/, 'chrome-extension://<id>') : null};
  }
  await tab.close();
  return out;
}

const report = {build: null, fixture: {}, ubol: {}};

async function scenario(name, {extensions = [], viaSwitch = [], sets}) {
  const profile = await createProfile(`step1-${name}`);
  const extraArgs = viaSwitch.length ? [`--load-extension=${viaSwitch.join(',')}`] : [];
  const browser = await launch(profile, {resolver, extraArgs,
    featuresOff: viaSwitch.length ? ['DisableLoadExtensionCommandLineSwitch'] : []});
  const result = {name, extensions: []};
  try {
    report.build ||= (await browser.cdp.send('Browser.getVersion'));
    for (const path of extensions) {
      const {id, ms} = await loadUnpacked(browser, path);
      result.extensions.push({id, loadMs: Math.round(ms), how: 'CDP Extensions.loadUnpacked'});
    }
    if (viaSwitch.length) {
      const targets = await waitFor(async () => (await browser.cdp.send('Target.getTargets')).targetInfos
        .filter(t => t.url.startsWith('chrome-extension://')).length && true, {timeout: 15000, what: 'extension target'}).catch(() => false);
      result.switchTargetSeen = !!targets;
    }
    // Wait for the rules, then for any extension page the install opened.
    for (const e of result.extensions) {
      const page = await extensionPage(browser, e.id, name.includes('ubol') ? 'dashboard.html' : 'probe.html');
      await sleep(name.includes('ubol') ? 6000 : 1000);   // uBlock Origin Lite picks its rulesets at first start
      e.state = await dnrState(page);
      e.dynamicRules = await page.eval('chrome.declarativeNetRequest.getDynamicRules().then(r => r.length)');
      e.sessionRules = await page.eval('chrome.declarativeNetRequest.getSessionRules().then(r => r.length)');
      if (name === 'fixture') {
        await page.eval(`chrome.declarativeNetRequest.updateDynamicRules({addRules: [{id: 10, priority: 1, action: {type: 'block'},
          condition: {urlFilter: '/dynamic.js'}}]})`);
        await page.eval(`chrome.declarativeNetRequest.updateSessionRules({addRules: [{id: 11, priority: 1, action: {type: 'block'},
          condition: {urlFilter: '/session.js'}}]})`);
        e.testMatch = await page.eval(`chrome.declarativeNetRequest.testMatchOutcome({url: 'http://ads.test/ad.js', type: 'script',
          initiator: 'http://page.test'}).then(r => r.matchedRules).catch(e => 'error: ' + e.message)`);
      }
      await page.close();
    }
    for (const set of sets) result[set] = await visit(browser, set);
  } finally {
    await browser.stop();
    result.netlog = await auditNetlog(browser.netlog);
    await removeProfile(profile);
  }
  await log(`step1 ${name} done`);
  return result;
}

report.fixture.control = await scenario('control', {sets: ['fixture', 'real']});
report.fixture.loaded = await scenario('fixture', {extensions: [fixtureDir], sets: ['fixture']});
report.ubol.unpackedCdp = await scenario('ubol', {extensions: [ubol], sets: ['real']});
report.ubol.commandLine = await scenario('ubol-switch', {viaSwitch: [ubol], sets: ['real']});

// ------------------------------------------------------------------------------------------------------------------ verdict

const verdict = {};
const fixture = report.fixture.loaded.fixture;
verdict.fixture = FIXTURE_CASES.map(c => {
  const r = fixture[c.id];
  const blocked = r.blockedByClient && !r.serverReached;
  const control = report.fixture.control.fixture[c.id];
  return {id: c.id, expected: c.blocked ? 'blocked' : 'allowed', observed: blocked ? 'blocked' : r.serverReached ? 'allowed' : 'other',
    pass: c.blocked ? blocked : r.serverReached, reachedWithoutExtension: control.serverReached};
});
for (const key of ['unpackedCdp', 'commandLine']) {
  const real = report.ubol[key].real;
  const stopped = c => !real[c.id].serverReached && (real[c.id].blockedByClient || !!real[c.id].redirectedToExtension);
  const count = list => ({
    total: list.length,
    blocked: list.filter(c => real[c.id].blockedByClient && !real[c.id].serverReached).length,
    redirectedToStub: list.filter(c => real[c.id].redirectedToExtension && !real[c.id].serverReached).length,
    reachedWithBlocker: list.filter(c => real[c.id].serverReached).length,
    reachedWithoutBlocker: list.filter(c => report.fixture.control.real[c.id].serverReached).length,
    stubs: list.filter(c => real[c.id].redirectedToExtension).map(c => ({url: c.url, to: real[c.id].redirectedToExtension, page: real[c.id].page})),
    notStopped: list.filter(c => !stopped(c)).map(c => ({url: c.url, error: real[c.id].networkError, reached: real[c.id].serverReached})),
    controlOnly: list.filter(c => !report.fixture.control.real[c.id].serverReached).map(c => ({url: c.url, error: report.fixture.control.real[c.id].networkError})),
  });
  verdict[`ubol_${key}`] = {adsAndTrackers: count(REAL_CASES), controls: count(REAL_CONTROLS)};
}
report.verdict = verdict;
await save('step1-dnr.json', report);
await server.close();
console.log(JSON.stringify(verdict, null, 1));
