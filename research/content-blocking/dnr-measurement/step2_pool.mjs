// Copyright 2026 Crescent Authors. MIT License.
// Step 2a: the limits as observed, and what happens to a person's blocker next to a built-in ruleset of 30,000 or 150,000
// rules: install order, restarts, turning extensions and rulesets off and on, and a built-in that grows with an update.
//
// The built-in is stood in for by an extension loaded the way a person loads one (a folder dragged onto chrome://extensions,
// which persists): this build cannot add a component extension without being rebuilt. The person's blocker is uBlock Origin
// Lite or a synthetic heavy blocker.
//
//   node step2_pool.mjs <unpacked uBOL folder> [--only name,name]
import {readFileSync} from 'node:fs';
import {cp, mkdir, rm} from 'node:fs/promises';
import {join, resolve} from 'node:path';
import {config, createProfile, startServer, resolverRules, launch, openTab, extensionsPage, extensionsInfo, enableDeveloperMode,
  setExtensionEnabled, extensionPage, dnrState, buildDriver, driver, packCrx, loadUnpacked, removeProfile, save, log, sleep, waitFor, run, checkDisk} from './harness.mjs';

const args = process.argv.slice(2);
const only = args.includes('--only') ? args.splice(args.indexOf('--only'), 2)[1].split(',') : null;
const ubolSource = resolve(args[0]);
const {work} = config();
const ext = join(work, 'ext', 'pool');
await mkdir(ext, {recursive: true});
const dylib = await buildDriver();

// ------------------------------------------------------------------------------------------------------------------ fixtures

async function make(dir, name, rulesets, {version = '1.0'} = {}) {
  await run('python3', ['-I', new URL('./make_extension.py', import.meta.url).pathname, dir, '--name', name, '--version', version,
    ...rulesets.flatMap(r => ['--ruleset', r])]);
  return dir;
}

const split = (prefix, parts, size, enabled = parts) => Array.from({length: parts}, (_, i) => `${prefix}${i + 1}:${size}${i < enabled ? '' : ':off'}`);
// The built-in stand-ins: three rulesets, one per switch.
const B30 = await make(join(ext, 'builtin30'), 'builtin', ['ads:14000', 'trackers:13000', 'cookies:3000']);
const B150 = await make(join(ext, 'builtin150'), 'builtin', ['ads:70000', 'trackers:70000', 'cookies:10000']);
// The same 150,000 rules split finely.
const B150split = await make(join(ext, 'builtin150split'), 'builtin', split('part', 15, 10000));
// A heavy blocker the person installed: 34 rulesets of 10,000 rules; 8 on at install, more turned on by the person.
const HEAVY = await make(join(ext, 'heavy'), 'heavy', split('list', 34, 10000, 8));
const UBOL = join(ext, 'ubol');
await rm(UBOL, {recursive: true, force: true});
await cp(ubolSource, UBOL, {recursive: true});
const ubolManifest = JSON.parse(readFileSync(join(UBOL, 'manifest.json'), 'utf8'));
const ubolSets = ubolManifest.declarative_net_request.rule_resources.map(r => ({id: r.id, rules: JSON.parse(readFileSync(join(UBOL, r.path.replace(/^\//, '')), 'utf8')).length, enabled: r.enabled}));
const ruleCounts = {
  builtin30: {ads: 14000, trackers: 13000, cookies: 3000},
  builtin150: {ads: 70000, trackers: 70000, cookies: 10000},
  builtin150split: Object.fromEntries(Array.from({length: 15}, (_, i) => [`part${i + 1}`, 10000])),
  heavy: Object.fromEntries(Array.from({length: 34}, (_, i) => [`list${i + 1}`, 10000])),
  ubol: Object.fromEntries(ubolSets.map(r => [r.id, r.rules])),
};

const server = await startServer();
const resolver = resolverRules({port: server.port, testHosts: ['*.test', 'cdn.taboola.com', 'static.criteo.net']});
const report = {rulesInEach: ruleCounts, scenarios: {}};

// --------------------------------------------------------------------------------------------------------------- the browser

async function session(name) {
  const profile = await createProfile(`pool-${name}`);
  const d = await driver(dylib, name);
  const ids = {};      // label -> {id, kind}
  let browser;
  const s = {
    profile, d, ids, steps: [],
    get browser() { return browser; },
    async start() { browser = await launch(profile, {resolver, env: d.env, externalProviders: true}); await sleep(1500); },
    async restart() { await browser.stop(); await s.start(); await sleep(4000); },
    // Drag a folder (or CRX) onto chrome://extensions with Developer mode on, and accept the prompt for a CRX.
    async drop(label, kind, path) {
      const page = await extensionsPage(browser);
      await enableDeveloperMode(page);
      const before = (await extensionsInfo(page)).map(e => [e.id, e.version]);
      await sleep(300);
      const started = Date.now();
      await d.send('dropfile', path);
      // A new CRX asks first; an update from the same page may install without asking.
      const added = await waitFor(async () => {
        const found = (await extensionsInfo(page)).find(e => !before.some(([id, v]) => id === e.id && v === e.version));
        if (found) return found;
        if (path.endsWith('.crx') && (await d.send('tree', 'Add extension')).includes('AXButton "Add extension"')) { await d.send('press', 'Add extension'); await sleep(1000); }
        return null;
      }, {what: `install of ${label}`, timeout: 90000, step: 300});
      ids[label] = {id: added.id, kind};
      await sleep(kind === 'ubol' ? 6000 : 2500);
      await page.close();
      return Date.now() - started;
    },
    async call(label, expression) {
      const page = await extensionPage(browser, ids[label].id, ids[label].kind === 'ubol' ? 'dashboard.html' : 'probe.html');
      try { return await page.eval(expression, {timeout: 120000}); } finally { await page.close(); }
    },
    // Turn rulesets on or off through the extension's own API, as its settings page would. Answers "ok" or the error text.
    // uBlock Origin Lite keeps its own list of enabled rulesets and restores it at start, so it is asked the way its settings
    // page asks it ("applyRulesets"); a refusal's words are then read by making the same API call directly.
    async rulesets(label, enable = [], disable = []) {
      const call = `chrome.declarativeNetRequest.updateEnabledRulesets(${JSON.stringify({enableRulesetIds: enable, disableRulesetIds: disable})}).then(() => 'ok', e => e.message)`;
      let answer;
      if (ids[label].kind === 'ubol') {
        const wanted = `[...(await chrome.declarativeNetRequest.getEnabledRulesets()).filter(x => !${JSON.stringify(disable)}.includes(x)), ...${JSON.stringify(enable)}]`;
        const now = await s.call(label, `(async () => { await chrome.runtime.sendMessage({what: 'applyRulesets', enabledRulesets: ${wanted}}); return chrome.declarativeNetRequest.getEnabledRulesets(); })()`);
        answer = enable.every(x => now.includes(x)) ? 'ok' : await s.call(label, call);
      } else answer = await s.call(label, call);
      await sleep(300);
      return answer;
    },
    // Turn rulesets on one at a time, in the order given, until the browser refuses one.
    async enableUntilRefused(label, order) {
      const done = [];
      for (const id of order) {
        const answer = await s.rulesets(label, [id]);
        if (answer !== 'ok') return {enabled: done.length, rules: done.reduce((n, x) => n + ruleCounts[ids[label].kind][x], 0), refused: id, refusedRules: ruleCounts[ids[label].kind][id], error: answer};
        done.push(id);
      }
      return {enabled: done.length, rules: done.reduce((n, x) => n + ruleCounts[ids[label].kind][x], 0), refused: null};
    },
    async toggle(label, enabled) {
      const page = await extensionsPage(browser);
      const answer = await setExtensionEnabled(page, ids[label].id, enabled);
      await sleep(2500);
      await page.close();
      return answer;
    },
    // For every extension: state, enabled rulesets and their rules, available count, warnings, and which rulesets really block.
    async observe(step) {
      const page = await extensionsPage(browser);
      const info = await extensionsInfo(page);
      await page.close();
      const out = {step, extensions: {}};
      for (const [label, {id, kind}] of Object.entries(ids)) {
        const e = info.find(x => x.id === id);
        const entry = {state: e?.state ?? 'absent', warnings: [...(e?.runtimeWarnings || []), ...(e?.installWarnings || [])]};
        if (e?.state === 'ENABLED') {
          const state = await s.call(label, `(async () => ({enabled: await chrome.declarativeNetRequest.getEnabledRulesets(), available: await chrome.declarativeNetRequest.getAvailableStaticRuleCount()}))()`);
          entry.available = state.available;
          entry.enabledRulesets = state.enabled.length;
          entry.enabledRules = state.enabled.reduce((n, x) => n + ruleCounts[kind][x], 0);
          entry.enabled = compact(state.enabled);
          if (kind !== 'ubol') entry.blocking = await markers(browser, e.name, Object.keys(ruleCounts[kind]), new Set(state.enabled));
        }
        out.extensions[label] = entry;
      }
      s.steps.push(out);
      return out;
    },
  };
  await s.start();
  return s;
}

function compact(list) {
  return list.length > 8 ? `${list.slice(0, 3).join(',')},…,${list.slice(-2).join(',')} (${list.length})` : list.join(',');
}

// Behaviour, not only the API: each synthetic ruleset blocks its own marker host.
async function markers(browser, name, rulesets, enabled) {
  const tab = await openTab(browser, 'http://page.test/markers.html');
  const results = await tab.eval(`Promise.all(${JSON.stringify(rulesets)}.map(id => fetch('http://marker-${name}-' + id + '.test/x', {mode: 'no-cors', cache: 'no-store'}).then(() => [id, false], () => [id, true])))`);
  await tab.close();
  const blocking = results.filter(([, blocked]) => blocked).map(([id]) => id);
  const matches = rulesets.every(id => blocking.includes(id) === enabled.has(id));
  return {rulesetsBlocking: blocking.length, agreesWithEnabledList: matches};
}

async function scenario(name, fn) {
  if (only && !only.includes(name)) return;
  await checkDisk();
  const s = await session(name);
  const result = {};
  try { await fn(s, result); } catch (error) { result.error = String(error.stack || error); }
  result.steps = s.steps;
  await s.browser.stop();
  await removeProfile(s.profile);
  report.scenarios[name] = result;
  await log(`pool ${name}: ${result.error ? 'ERROR ' + result.error.split('\n')[0] : 'done'}`);
  await save(only ? `step2-pool-${only.join('-')}.json` : 'step2-pool.json', report);
}

// ------------------------------------------------------------------------------------------------------------------ limits

await scenario('limits', async (s, result) => {
  const LIMITS = await make(join(ext, 'limits'), 'limits', [...split('big', 3, 100000, 0), 'base:30000', 'one:1:off', 'small:100:off']);
  ruleCounts.limits = {big1: 100000, big2: 100000, big3: 100000, base: 30000, one: 1, small: 100};
  await s.drop('limits', 'limits', LIMITS);
  result.constants = await s.call('limits', `(() => { const d = chrome.declarativeNetRequest; const o = {}; for (const k of Object.keys(d)) if (typeof d[k] === 'number') o[k] = d[k]; return o; })()`);
  await s.observe('installed with 30,000 enabled');
  result.static = [];
  for (const id of ['big1', 'big2', 'big3']) result.static.push({enable: id, answer: await s.rulesets('limits', [id])});
  await s.observe('30,000 + 3 x 100,000 = 330,000');
  result.static.push({enable: 'one (rule 330,001)', answer: await s.rulesets('limits', ['one'])});
  result.static.push({enable: 'small swapped for big3', answer: await s.rulesets('limits', ['small'], ['big3'])});
  result.static.push({enable: 'big3 back', answer: await s.rulesets('limits', ['big3'])});
  await s.observe('after the refusals');
  await s.restart();
  await s.observe('after restart');
  // Dynamic and session rules.
  const attempt = (method, count, kind) => s.call('limits', `(async () => {
    const rules = Array.from({length: ${count}}, (_, i) => ({id: i + 1, priority: 1,
      action: ${kind === 'unsafe' ? `{type: 'redirect', redirect: {url: 'http://redirect.test/'}}` : `{type: 'block'}`},
      condition: ${kind === 'regex' ? `{regexFilter: '/r' + i + '/[0-9]+'}` : `{urlFilter: '||dyn' + i + '.example^'}`}}));
    const d = chrome.declarativeNetRequest;
    const old = (await d.${method.replace('update', 'get')}()).map(r => r.id);
    const t = performance.now();
    try { await d.${method}({removeRuleIds: old, addRules: rules}); return {ok: true, ms: Math.round(performance.now() - t)}; }
    catch (e) { return {ok: false, error: e.message, ms: Math.round(performance.now() - t)}; } })()`);
  result.dynamic = [];
  for (const [count, kind] of [[30000, 'safe'], [30001, 'safe'], [5000, 'unsafe'], [5001, 'unsafe'], [1000, 'regex'], [1001, 'regex'], [14889, 'safe']])
    result.dynamic.push({count, kind, ...await attempt('updateDynamicRules', count, kind)});
  result.session = [];
  for (const [count, kind] of [[5000, 'safe'], [5001, 'safe'], [5000, 'unsafe'], [5001, 'unsafe']])
    result.session.push({count, kind, ...await attempt('updateSessionRules', count, kind)});
  result.dynamic.push({count: 30000, kind: 'safe, kept for the restart', ...await attempt('updateDynamicRules', 30000, 'safe')});
  await s.observe('with 30,000 dynamic rules');
  await s.restart();
  result.afterRestartDynamic = await s.call('limits', `chrome.declarativeNetRequest.getDynamicRules().then(r => r.length)`);
});

await scenario('oversize-manifest', async (s, result) => {
  // Rulesets enabled in the manifest that exceed everything an extension can have: which load?
  const dir = await make(join(ext, 'oversize'), 'oversize', ['first:200000', 'second:200000', 'third:20000']);
  ruleCounts.oversize = {first: 200000, second: 200000, third: 20000};
  await s.drop('oversize', 'oversize', dir);
  await s.observe('420,000 enabled in the manifest');
});

// One ruleset of one rule more than any extension can have, in a Profile with nothing else.
await scenario('oversize-one-ruleset', async (s, result) => {
  const dir = await make(join(ext, 'oneset'), 'oneset', ['only:330001']);
  ruleCounts.oneset = {only: 330001};
  try {
    await s.drop('oneset', 'oneset', dir);
    await s.observe('one ruleset of 330,001');
  } catch (error) {
    result.refused = {error: error.message};
    const page = await extensionsPage(s.browser);
    result.refused.pageText = await page.eval(`(() => { const out = []; const walk = r => { for (const e of r.querySelectorAll('*')) { if (e.shadowRoot) walk(e.shadowRoot); if (/error/i.test(e.id || e.tagName) && e.textContent.trim()) out.push(e.textContent.trim().replace(/\\s+/g, ' ').slice(0, 400)); } }; walk(document); return [...new Set(out)].slice(0, 8); })()`);
    await page.close();
    result.refused.dialog = (await s.d.send('tree')).split('\n').map(x => x.trim()).filter(x => /rule|Could not|Failed/i.test(x)).slice(0, 8);
  }
});

// ------------------------------------------------------------------------------------------------------------- the pool

for (const [label, dir, kind] of [['builtin30', B30, 'builtin30'], ['builtin150', B150, 'builtin150']]) {
  // The built-in first, then uBlock Origin Lite, with everything uBOL offers turned on.
  await scenario(`${label}-then-ubol`, async (s) => {
    await s.drop('builtin', kind, dir);
    await s.observe('built-in installed');
    await s.drop('ubol', 'ubol', UBOL);
    await s.observe('uBOL installed (defaults)');
    const off = ubolSets.filter(r => !r.enabled).sort((a, b) => b.rules - a.rules).map(r => r.id);
    const answer = await s.enableUntilRefused('ubol', off);
    s.steps.push({step: 'uBOL: turn on its other rulesets, largest first, until refused', answer});
    await s.observe('uBOL with all it can enable');
    await s.restart();
    await s.observe('after restart');
  });
  // The built-in first, then a heavy blocker turned up as far as it goes.
  await scenario(`${label}-then-heavy`, async (s) => {
    await s.drop('builtin', kind, dir);
    await s.drop('heavy', 'heavy', HEAVY);
    await s.observe('built-in, then heavy blocker (80,000 on at install)');
    const answer = await s.enableUntilRefused('heavy', Array.from({length: 26}, (_, i) => `list${i + 9}`));
    s.steps.push({step: 'heavy: turn on more lists until refused', answer});
    await s.observe('heavy at its ceiling');
    await s.restart();
    await s.observe('after restart');
    await s.toggle('heavy', false);
    await s.observe('heavy turned off on chrome://extensions');
    await s.toggle('heavy', true);
    await s.observe('heavy turned on again');
    await s.toggle('builtin', false);
    await s.observe('built-in turned off on chrome://extensions');
    const more = await s.enableUntilRefused('heavy', Array.from({length: 34}, (_, i) => `list${i + 1}`));
    s.steps.push({step: 'heavy: turn on more lists while the built-in is off', answer: more});
    await s.observe('heavy took what the built-in freed');
    await s.toggle('builtin', true);
    await s.observe('built-in turned on again');
    await s.restart();
    await s.observe('after restart');
  });
}

// A heavy blocker already holding the pool when the built-in arrives (an existing Profile updating into built-in blocking).
for (const [label, dir, kind] of [['builtin30', B30, 'builtin30'], ['builtin150', B150, 'builtin150'], ['builtin150split', B150split, 'builtin150split']]) {
  await scenario(`heavy-then-${label}`, async (s) => {
    await s.drop('heavy', 'heavy', HEAVY);
    const answer = await s.enableUntilRefused('heavy', Array.from({length: 26}, (_, i) => `list${i + 9}`));
    s.steps.push({step: 'heavy alone: turn on lists until refused', answer});
    await s.observe('heavy alone at its ceiling');
    await s.drop('builtin', kind, dir);
    await s.observe('built-in installed after the heavy blocker');
    await s.restart();
    await s.observe('after restart');
    await s.toggle('heavy', false);
    await s.observe('heavy turned off');
    await s.restart();
    await s.observe('after a restart with heavy off');
    await s.toggle('heavy', true);
    await s.observe('heavy turned on again');
    await s.restart();
    await s.observe('after restart');
  });
}

// Crescent's own switches: the built-in turns its rulesets off through its API (its enabled state stays on), the person's
// blocker takes the room, and the switch is turned back on.
for (const [label, dir, kind] of [['builtin30', B30, 'builtin30'], ['builtin150', B150, 'builtin150']]) {
  await scenario(`switch-off-on-${label}`, async (s) => {
    await s.drop('builtin', kind, dir);
    await s.drop('heavy', 'heavy', HEAVY);
    await s.enableUntilRefused('heavy', Array.from({length: 26}, (_, i) => `list${i + 9}`));
    await s.observe('heavy at its ceiling');
    s.steps.push({step: 'switch off: built-in disables its three rulesets', answer: await s.rulesets('builtin', [], ['ads', 'trackers', 'cookies'])});
    await s.observe('switches off');
    const more = await s.enableUntilRefused('heavy', Array.from({length: 34}, (_, i) => `list${i + 1}`));
    s.steps.push({step: 'heavy: turn on more lists', answer: more});
    await s.observe('heavy took the room');
    for (const id of ['ads', 'trackers', 'cookies']) s.steps.push({step: `switch on again: ${id}`, answer: await s.rulesets('builtin', [id])});
    await s.observe('after switching back on');
    await s.restart();
    await s.observe('after restart');
  });
}

// The built-in grows with a browser update (lists ship inside releases) while the person's blocker holds the rest of the
// pool: packed installs, version 1 then 2 (bigger) then 3 (bigger still), as an update would install them.
await scenario('update-builtin-grows', async (s) => {
  const dirs = [];
  let key = null;
  for (const [version, ads] of [['1.0', 70000], ['2.0', 80000], ['3.0', 60000], ['4.0', 70000]]) {
    const dir = await make(join(ext, `update-${version}`), 'builtin', [`ads:${ads}`, 'trackers:70000', 'cookies:10000'], {version});
    const packed = await packCrx(dir, key);
    key ||= packed.pem;
    dirs.push({version, ads, crx: packed.crx});
  }
  const install = async v => {
    ruleCounts[`update${v.version}`] = {ads: v.ads, trackers: 70000, cookies: 10000};
    await s.drop('builtin', `update${v.version}`, v.crx);
  };
  await install(dirs[0]);
  await s.drop('heavy', 'heavy', HEAVY);
  const answer = await s.enableUntilRefused('heavy', Array.from({length: 26}, (_, i) => `list${i + 9}`));
  s.steps.push({step: 'heavy: turn on lists until refused', answer});
  await s.observe('built-in 1.0 (150,000) and heavy at its ceiling');
  await install(dirs[1]);
  await s.observe('built-in updated to 2.0 (160,000)');
  await install(dirs[2]);
  await s.observe('built-in updated to 3.0 (140,000)');
  await install(dirs[3]);
  await s.observe('built-in updated to 4.0 (150,000 again)');
  await s.restart();
  await s.observe('after restart');
  await rm(key, {force: true});
});

await server.close();
await log('step2 pool finished');
