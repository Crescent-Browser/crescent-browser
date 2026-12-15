// Copyright 2026 Crescent Authors. MIT License.
// Step 2b: install time, startup time and memory with each set of rules, several runs each, conditions taken in turn so that
// other work on the computer falls on all of them alike. Headless; the extensions are loaded unpacked.
//
//   install  a new Profile each run: the time CDP's "Load unpacked" takes (reading, indexing and loading the rules), then the
//            time until a request is really stopped
//   start    a copy of a prepared Profile each run: launch with a page that asks for a blocked address at once and again
//            every 50 ms; time to the DevTools endpoint, to the page request, to page load, whether any request got through
//            before the rules were ready, Chromium's own ruleset loading times, and the memory of the whole browser
//
//   node step2_perf.mjs <converted lists folder> <unpacked uBOL folder> [--runs 10] [--only a,b] [--part install|start]
import {readFileSync, readdirSync, statSync} from 'node:fs';
import {cp, mkdir, rm} from 'node:fs/promises';
import {join, resolve} from 'node:path';
import {config, createProfile, startServer, resolverRules, launch, openTab, extensionsPage, extensionsInfo, enableDeveloperMode,
  extensionPage, loadUnpacked, buildDriver, driver, removeProfile, save, log, sleep, waitFor, run, memory, summary, checkDisk} from './harness.mjs';

const args = process.argv.slice(2);
const option = (name, fallback) => args.includes(name) ? args.splice(args.indexOf(name), 2)[1] : fallback;
const RUNS = Number(option('--runs', '10'));
const only = option('--only', null)?.split(',');
const part = option('--part', null);
const [converted, ubolSource] = args.map(a => resolve(a));
const {work} = config();
const base = join(work, 'ext', 'perf');
await rm(base, {recursive: true, force: true});
await mkdir(base, {recursive: true});
const dylib = await buildDriver();

async function make(dir, name, spec) {
  await run('python3', ['-I', new URL('./make_extension.py', import.meta.url).pathname, dir, '--name', name, ...spec]);
}
const synth = (dir, rulesets) => make(dir, 'builtin', rulesets.flatMap(r => ['--ruleset', r]));
const listFiles = kind => ['ads', 'trackers', 'cookie-banners'].flatMap(n => ['--file', `${n.replace('-', '')}:${join(converted, `${n}.${kind}.json`)}`]);

// A host that the converted ad list blocks outright (no types, no other condition), taken from the files themselves.
function listMarker() {
  const rules = JSON.parse(readFileSync(join(converted, 'ads.merged.json')));
  const rule = rules.find(r => r.action.type === 'block' && r.condition.requestDomains && !r.condition.resourceTypes && !r.condition.excludedResourceTypes && !r.condition.initiatorDomains);
  return rule.condition.requestDomains.find(h => h.split('.').length === 2);
}
const LIST_HOST = listMarker();
const UBOL_HOST = 'static.criteo.net';
const BUILTIN_HOST = 'marker-builtin-ads.test';

const CONDITIONS = {
  'none': {extensions: [], markers: []},
  'synthetic-30k': {extensions: [{kind: 'make', make: d => synth(d, ['ads:14000', 'trackers:13000', 'cookies:3000'])}], markers: [BUILTIN_HOST]},
  'synthetic-150k': {extensions: [{kind: 'make', make: d => synth(d, ['ads:70000', 'trackers:70000', 'cookies:10000'])}], markers: [BUILTIN_HOST]},
  'lists-merged': {extensions: [{kind: 'make', make: d => make(d, 'builtin', listFiles('merged'))}], markers: [LIST_HOST]},
  'lists-naive': {extensions: [{kind: 'make', make: d => make(d, 'builtin', listFiles('naive'))}], markers: [LIST_HOST]},
  'lists-merged-dynamic': {extensions: [{kind: 'dynamic'}], markers: [LIST_HOST]},
  'ubol': {extensions: [{kind: 'ubol'}], markers: [UBOL_HOST]},
  'ubol+synthetic-150k': {extensions: [{kind: 'make', make: d => synth(d, ['ads:70000', 'trackers:70000', 'cookies:10000'])}, {kind: 'ubol'}], markers: [BUILTIN_HOST, UBOL_HOST]},
};
const names = Object.keys(CONDITIONS).filter(n => !only || only.includes(n));

// An extension with no static rulesets, whose rules are added through updateDynamicRules.
async function dynamicExtension(dir) {
  await mkdir(dir, {recursive: true});
  const {writeFile} = await import('node:fs/promises');
  await writeFile(join(dir, 'manifest.json'), JSON.stringify({manifest_version: 3, name: 'builtin', version: '1.0', permissions: ['declarativeNetRequest']}));
  await writeFile(join(dir, 'probe.html'), '<!doctype html><title>probe</title>');
}
const allRules = ['ads', 'trackers', 'cookie-banners'].flatMap(n => JSON.parse(readFileSync(join(converted, `${n}.merged.json`)))).map((r, i) => ({...r, id: i + 1}));

// Adds the converted lists as dynamic rules (leaving out the regular expressions the browser calls too large).
async function addDynamic(browser, id) {
  const page = await extensionPage(browser, id);
  const regex = allRules.filter(r => r.condition.regexFilter);
  const supported = await page.eval(`Promise.all(${JSON.stringify(regex.map(r => ({regex: r.condition.regexFilter, isCaseSensitive: !!r.condition.isUrlFilterCaseSensitive})))}.map(q => chrome.declarativeNetRequest.isRegexSupported(q).then(a => a.isSupported)))`);
  const drop = new Set(regex.filter((_, i) => !supported[i]).map(r => r.id));
  const rules = allRules.filter(r => !drop.has(r.id));
  const client = await page.eval(`(async () => { const rules = ${JSON.stringify(rules)}; const t = performance.now();
    await chrome.declarativeNetRequest.updateDynamicRules({addRules: rules}); return performance.now() - t; })()`, {timeout: 120000});
  await page.close();
  return {rules: rules.length, leftOutRegex: drop.size, updateMs: Math.round(client)};
}

async function prepare(condition, dir) {
  const paths = [];
  for (const [i, e] of CONDITIONS[condition].extensions.entries()) {
    const path = join(dir, `ext${i}`);
    if (e.kind === 'make') await e.make(path);
    if (e.kind === 'ubol') await cp(ubolSource, path, {recursive: true});
    if (e.kind === 'dynamic') await dynamicExtension(path);
    paths.push({path, kind: e.kind});
  }
  return paths;
}

// Addresses shaped like a page's own requests (seeded, the same in every run).
const VARIED = `(async () => { let seed = 11; const r = n => { seed = (seed * 48271) % 2147483647; return seed % n; };
  const words = ['static', 'assets', 'app', 'vendor', 'chunk', 'main', 'images', 'media', 'api', 'v2', 'user', 'search', 'item', 'font', 'style', 'player', 'gallery', 'news', 'product', 'cart'];
  const word = () => words[r(words.length)]; const ends = ['.js', '.css', '.png', '.jpg', '.woff2', '.json', '', '.svg'];
  const urls = Array.from({length: 600}, (_, i) => 'http://' + word() + r(40) + '.test/' + word() + '/' + word() + '-' + word() + i + ends[r(ends.length)] + (r(3) ? '' : '?id=' + r(100000) + '&utm_source=' + word()));
  for (let i = 0; i < urls.length; i += 20) await Promise.all(urls.slice(i, i + 20).map(u => fetch(u, {mode: 'no-cors', cache: 'no-store'}).catch(() => {})));
  return urls.length; })()`;

const server = await startServer((host, url) => {
  if (host !== 'page.test' || !url.pathname.startsWith('/start')) return null;
  const markers = JSON.parse(url.searchParams.get('m') || '[]');
  return {type: 'text/html', body: `<!doctype html><title>start</title>
${markers.map(m => `<script src="http://${m}/parser.js"></script>`).join('')}
<script>window.log = []; window.done = (async () => { for (let i = 0; i < 40; i++) { for (const m of ${JSON.stringify(markers)}) {
  const at = performance.timeOrigin + performance.now();
  const blocked = await fetch('http://' + m + '/probe?i=' + i, {mode: 'no-cors', cache: 'no-store'}).then(() => false, () => true);
  window.log.push([at, m, blocked]); } await new Promise(r => setTimeout(r, 50)); } return window.log; })();</script>`};
});
const hosts = ['*.test', LIST_HOST, UBOL_HOST];
const resolver = resolverRules({port: server.port, testHosts: hosts});

const report = {runs: RUNS, conditions: names, markers: {list: LIST_HOST, ubol: UBOL_HOST, builtin: BUILTIN_HOST}, install: {}, start: {}, templates: {},
  startedAt: new Date().toISOString()};
const loadNow = async () => (await run('sysctl', ['-n', 'vm.loadavg'])).stdout.trim();

function indexedBytes(dir) {
  let total = 0;
  try { for (const f of readdirSync(join(dir, '_metadata', 'generated_indexed_rulesets'))) total += statSync(join(dir, '_metadata', 'generated_indexed_rulesets', f)).size; } catch {}
  return total;
}

// ------------------------------------------------------------------------------------------------------------------ install

if (part !== 'start') {
  for (let r = 0; r < RUNS; r++) {
    const order = names.slice(r % names.length).concat(names.slice(0, r % names.length)).filter(n => n !== 'none');
    for (const name of order) {
      await checkDisk();
      const dir = join(base, `install-${name}-${r}`);
      const paths = await prepare(name, dir);
      const profile = await createProfile(`inst-${name}`);
      const browser = await launch(profile, {resolver});
      const record = {run: r, load: await loadNow()};
      try {
        await sleep(2000);
        const tab = await openTab(browser, 'http://page.test/blank.html');
        const began = process.hrtime.bigint();
        const since = () => Number(process.hrtime.bigint() - began) / 1e6;
        record.loadMs = [];
        for (const p of paths) {
          const {id, ms} = await loadUnpacked(browser, p.path);
          record.loadMs.push(Math.round(ms));
          if (p.kind === 'dynamic') record.dynamic = await addDynamic(browser, id);
        }
        record.loadedMs = Math.round(since());
        for (const marker of CONDITIONS[name].markers)
          await waitFor(() => tab.eval(`fetch('http://${marker}/install', {mode: 'no-cors', cache: 'no-store'}).then(() => false, () => true)`), {step: 10, timeout: 60000, what: `blocking ${marker}`});
        record.activeMs = Math.round(since());
        record.indexedBytes = paths.reduce((n, p) => n + indexedBytes(p.path), 0);
      } catch (error) { record.error = error.message; }
      await browser.stop();
      await removeProfile(profile);
      await rm(dir, {recursive: true, force: true});
      (report.install[name] ||= []).push(record);
      await log(`install ${name} #${r}: ${record.error ?? `${record.activeMs} ms`}`);
      await save('step2-perf-partial.json', report);
    }
  }
}

// ------------------------------------------------------------------------------------------------------------- start, memory

if (part !== 'install') {
  // One prepared Profile per condition: extensions added the way a person adds them, then the browser closed cleanly.
  const templates = {};
  for (const name of names) {
    const dir = join(base, `template-${name}`);
    const paths = await prepare(name, dir);
    const profile = await createProfile(`tmpl-${name}`);
    const d = await driver(dylib, `tmpl-${name}`);
    const browser = await launch(profile, {resolver, env: d.env});
    await sleep(2000);
    const page = await extensionsPage(browser);
    await enableDeveloperMode(page);
    const info = {};
    for (const p of paths) {
      const before = (await extensionsInfo(page)).length;
      await d.send('dropfile', p.path);
      await waitFor(async () => (await extensionsInfo(page)).length > before, {timeout: 120000, what: `load ${name}`});
      await sleep(p.kind === 'ubol' ? 8000 : 3000);
      if (p.kind === 'dynamic') info.dynamic = await addDynamic(browser, (await extensionsInfo(page)).at(-1).id);
    }
    info.extensions = (await extensionsInfo(page)).map(e => ({name: e.name, state: e.state, location: e.location, warnings: e.installWarnings.length + e.runtimeWarnings.length}));
    for (const e of await extensionsInfo(page)) {
      const probe = await extensionPage(browser, e.id, e.name === 'uBlock Origin Lite' ? 'dashboard.html' : 'probe.html');
      (info.dnr ||= []).push({name: e.name, ...await probe.eval(`(async () => ({rulesets: (await chrome.declarativeNetRequest.getEnabledRulesets()).length,
        available: await chrome.declarativeNetRequest.getAvailableStaticRuleCount(), dynamic: (await chrome.declarativeNetRequest.getDynamicRules()).length}))()`)});
      await probe.close();
    }
    info.indexedBytes = paths.reduce((n, p) => n + indexedBytes(p.path), 0);
    await page.close();
    await sleep(2000);
    await browser.stop();
    report.templates[name] = info;
    templates[name] = profile;
    await log(`template ${name}: ${JSON.stringify(info.dnr)}`);
  }
  for (let r = 0; r < RUNS; r++) {
    const order = names.slice(r % names.length).concat(names.slice(0, r % names.length));
    for (const name of order) {
      await checkDisk();
      const copy = await createProfile(`start-${name}`);
      await rm(copy.udd, {recursive: true, force: true});
      await cp(templates[name].udd, copy.udd, {recursive: true, filter: s => !/\/(Singleton[^/]*|DevToolsActivePort)$/.test(s)});
      const markers = CONDITIONS[name].markers;
      const record = {run: r, load: await loadNow()};
      const mark = server.hits.length;
      const url = `http://page.test/start.html?m=${encodeURIComponent(JSON.stringify(markers))}`;
      let browser;
      try {
        browser = await launch(copy, {resolver, url});
        record.endpointMs = Math.round(browser.endpointMs);
        const pageHit = await waitFor(() => server.hits.slice(mark).find(h => h.host === 'page.test' && h.path === '/start.html'), {timeout: 60000, step: 10, what: 'start page'});
        record.pageRequestMs = pageHit.at - browser.startedAt;
        const {targetInfos} = await browser.cdp.send('Target.getTargets');
        const target = targetInfos.find(t => t.type === 'page' && t.url.startsWith('http://page.test/start.html'));
        const {sessionId} = await browser.cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true});
        const evaluate = async expression => (await browser.cdp.send('Runtime.evaluate', {expression, awaitPromise: true, returnByValue: true}, sessionId)).result.value;
        await waitFor(() => evaluate('!!window.done'), {timeout: 30000, step: 20, what: 'page script'});
        const entries = await evaluate('window.done');
        record.loadEventMs = Math.round(await evaluate('new Promise(r => setTimeout(() => r(performance.timeOrigin + performance.getEntriesByType("navigation")[0].loadEventEnd), 100))') - browser.startedAt);
        const markerHits = server.hits.slice(mark).filter(h => markers.includes(h.host));
        record.requestsThrough = markerHits.length;
        record.parserRequestsThrough = markerHits.filter(h => h.path === '/parser.js').length;
        record.probes = entries.length;
        record.probesBlocked = entries.filter(e => e[2]).length;
        record.otherPages = targetInfos.filter(t => t.type === 'page' && t.targetId !== target.targetId).map(t => t.url.split('?')[0].slice(0, 60));
        await sleep(Math.max(0, 20000 - (Date.now() - browser.startedAt)));
        const readings = [];
        for (let i = 0; i < 3; i++) { readings.push(await memory(browser.pid)); await sleep(1500); }
        const middle = key => summary(readings.map(key)).median;
        record.memory = {footprintMiB: middle(m => m.footprint_mib), browserMiB: middle(m => m.by_type.browser?.footprint_mib ?? 0),
          extensionMiB: middle(m => m.by_type.extension?.footprint_mib ?? 0), rendererMiB: middle(m => m.by_type.renderer?.footprint_mib ?? 0),
          browserPeakMiB: middle(m => m.by_type.browser?.lifetime_max_mib ?? 0), processes: readings[0].processes, pressure: readings[2].machine.pressure,
          swapUsedMiB: readings[2].machine.swap_used_mib};
        const histograms = async () => Object.fromEntries((await browser.cdp.send('Browser.getHistograms', {query: 'DeclarativeNetRequest'})).histograms
          .map(h => [h.name.replace('Extensions.DeclarativeNetRequest.', ''), {count: h.count, sum: h.sum}]));
        record.histograms = await histograms();
        // What matching costs: 600 requests of varied addresses and types, nearly none of them on a list, and Chromium's own
        // per-request evaluation time (microseconds) for exactly those.
        const asked = await evaluate(VARIED);
        const after = await histograms();
        const evaluation = 'EvaluateRequestTime.AllExtensions3';
        const count = (after[evaluation]?.count ?? 0) - (record.histograms[evaluation]?.count ?? 0);
        record.matching = {requests: asked, evaluations: count, meanMicroseconds: count ? Math.round(((after[evaluation].sum - (record.histograms[evaluation]?.sum ?? 0)) / count) * 10) / 10 : null};
      } catch (error) { record.error = error.message; }
      if (browser) await browser.stop();
      await removeProfile(copy);
      (report.start[name] ||= []).push(record);
      await log(`start ${name} #${r}: ${record.error ?? `page ${record.pageRequestMs} ms, ${record.memory.footprintMiB} MiB, through ${record.requestsThrough}`}`);
      await save('step2-perf-partial.json', report);
    }
  }
  for (const p of Object.values(templates)) await removeProfile(p);
}

// ------------------------------------------------------------------------------------------------------------------ summary

const table = {};
for (const name of names) {
  const t = table[name] = {};
  const install = (report.install[name] || []).filter(x => !x.error);
  if (install.length) {
    t.installLoadMs = summary(install.map(x => x.loadedMs));
    t.installActiveMs = summary(install.map(x => x.activeMs));
    t.indexedMiB = Math.round(install[0].indexedBytes / 1048576 * 10) / 10;
    if (install[0].dynamic) t.dynamicUpdateMs = summary(install.map(x => x.dynamic.updateMs));
  }
  const start = (report.start[name] || []).filter(x => !x.error);
  if (start.length) {
    for (const key of ['endpointMs', 'pageRequestMs', 'loadEventMs', 'requestsThrough']) t[key] = summary(start.map(x => x[key]));
    for (const key of ['footprintMiB', 'browserMiB', 'extensionMiB', 'rendererMiB', 'browserPeakMiB']) t[key] = summary(start.map(x => x.memory[key]));
    // Chromium records the time to load one ruleset in milliseconds (all of a run's rulesets are summed here) and the time to
    // evaluate one request in microseconds.
    t.rulesetLoadMsAllRulesets = summary(start.map(x => x.histograms.CreateVerifiedMatcherTime?.sum ?? 0));
    t.evaluationMicrosecondsPerRequest = summary(start.map(x => x.matching?.meanMicroseconds));
  }
  t.errors = [...(report.install[name] || []), ...(report.start[name] || [])].filter(x => x.error).length;
}
report.summary = table;
report.finishedAt = new Date().toISOString();
await save(part || only ? `step2-perf-${part || 'all'}${only ? '-' + only.join('_') : ''}.json` : 'step2-perf.json', report);
await server.close();
console.log(JSON.stringify(table, null, 1));
await log('step2 perf finished');
