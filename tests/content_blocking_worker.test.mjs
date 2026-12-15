// Copyright 2026 Crescent Authors. MIT License.
// The rules of the built-in blocker's service worker (chromium/crescent/content_blocking/extension/service_worker.js) that keep its declarativeNetRequest rules equal to what
// the browser's switches and the Profile's list of sites require, run against an in-memory chrome.storage and declarativeNetRequest (updateDynamicRules is atomic, as
// Chromium's is; getDynamicRules returns what is installed; isRegexSupported says no to an expression that is too big).
//
// The thing being tested: the installed rules are the truth. A worker that is stopped between changing the rules and recording that it did (a quit, an idle stop) must
// not believe its old record afterwards. "Interrupted" here means the worker is dead from the k-th call of a pass on (every later call fails, so it cannot even report
// the failure), either before that call took effect or just after; a new worker then starts on the same storage and rules, as the browser does at its next start.
//
// Not covered here: Chromium's own matching of the rules (tools/chromium-content-blocking-smoke.mjs does that in the browser), and the content script (its own test).
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {resolve} from 'node:path';
import test from 'node:test';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = resolve(fileURLToPath(import.meta.url), '../..');
export const WORKER_PATH = process.env.CRESCENT_SERVICE_WORKER || resolve(root, 'chromium/crescent/content_blocking/extension/service_worker.js');
const SOURCE = readFileSync(WORKER_PATH, 'utf8');

// A worker that is stopped must not leave an unhandled rejection behind (its failure report fails too): collected here, checked after the interruptions.
const unhandled = [];
process.on('unhandledRejection', reason => unhandled.push(reason));

const STATE_KEY = 'crescentBlocking';
const REPORT_KEY = 'crescentBlockingReport';

const rule = (id, condition) => ({id, priority: 1, action: {type: 'block'}, condition});
const FIXTURE = {
  ads: [1, 2, 3, 4, 5].map(i => rule(i, {urlFilter: `||ad${i}.example^`})),
  trackers: [1, 2, 3, 4].map(i => rule(100000 + i, i === 3 ? {regexFilter: 'TOOBIG-' + i} : {urlFilter: `||tracker${i}.example^`})),
  'cookie-banners': [1, 2, 3].map(i => rule(200000 + i, {urlFilter: `||consent${i}.example^`})),
};
const MANIFEST = {format: 'chromium-dnr-1', sequence: 1, lists: [
  ...Object.entries(FIXTURE).map(([name, rules]) => ({file: `rules-${name}.json`, name, ruleCount: rules.length, sha256: 'h-' + name})),
  {file: 'hiding-cookie-banners.json', name: 'cookie-banners-hiding', ruleCount: 0, sha256: 'h-hiding'}]};
const FILES = {'lists-manifest.json': MANIFEST, 'hiding-cookie-banners.json': {noHiding: [], noGeneric: [], exceptions: {}, sites: {}, genericAlways: [], genericByToken: {}},
  ...Object.fromEntries(Object.entries(FIXTURE).map(([name, rules]) => [`rules-${name}.json`, rules]))};

// What is on disk and in the browser: the extension's storage and its dynamic rules. It outlives a worker.
// `acks`: each acknowledgment the worker wrote, with the rules that were installed at that moment (what the browser would have found when it reloaded on it).
// `warnings`: what the worker logged. The switches below let a test hold or break a call.
function stores() { return {storage: new Map(), session: new Map(), rules: new Map(), acks: [], warnings: [], seq: 0, holdGet: null, holdUpdate: null, failGet: false, failUpdate: false, sessionBroken: false, failLocalSet: new Set(), failLocalGet: new Set()}; }

const sortRules = rules => [...rules].sort((a, b) => a.id - b.id);

// The rules the switches and the list of sites require, worked out here and not by the worker.
function expected(state) {
  const out = [];
  if (state.adsAndTrackers) out.push(...FIXTURE.ads, ...FIXTURE.trackers.filter(r => !r.condition.regexFilter));
  if (state.cookieBanners) out.push(...FIXTURE['cookie-banners']);
  state.sitesOff.forEach((host, i) => out.push({id: 900001 + i, priority: 10, action: {type: 'allowAllRequests'},
    condition: {regexFilter: '^https?://(www\\.)?' + host.replace(/\./g, '\\.') + '(:[0-9]+)?([/?#]|$)', resourceTypes: ['main_frame']}}));
  return sortRules(out);
}

// A worker: the source run once in a fresh context on the given stores. `crash` = {at, when}: from the at-th API call on, the worker is dead.
// `restart`: this worker starts with the browser (the session storage is empty); false = it wakes in the same browser session, with the session storage as it was.
function startWorker(st, crash = null, files = FILES, restart = true) {
  if (restart) st.session.clear();
  const probe = {calls: 0, dead: false, log: [], fetched: [], crash};
  const gate = async (name, effect) => {
    probe.calls += 1;
    probe.log.push(name);
    if (probe.dead) throw new Error('worker stopped');
    const hit = probe.crash && probe.calls === probe.crash.at;
    if (hit && probe.crash.when === 'before') { probe.dead = true; throw new Error('worker stopped'); }
    const result = await effect();
    if (hit) { probe.dead = true; throw new Error('worker stopped'); }
    return result;
  };
  const listeners = {changed: [], installed: [], startup: [], message: []};
  const area = (map, isSession = false) => ({
    get: key => gate('storage.get', async () => {
      if (!isSession && [].concat(key).some(k => st.failLocalGet.has(k))) throw new Error('a read failed');
      const out = {}; for (const k of [].concat(key)) if (map.has(k)) out[k] = structuredClone(map.get(k)); return out;
    }),
    set: values => gate('storage.set', async () => {
      if (isSession && st.sessionBroken) throw new Error('the session storage is broken');
      if (!isSession && Object.keys(values).some(k => st.failLocalSet.has(k))) throw new Error('a write failed');
      for (const [k, v] of Object.entries(values)) {
        map.set(k, structuredClone(v));
        if (!isSession && k === 'crescentBlockingAck') st.acks.push({session: v.session, seq: v.seq, rules: [...st.rules.keys()].sort((a, b) => a - b)});
      }
    }),
    remove: key => gate('storage.remove', async () => { if (isSession && st.sessionBroken) throw new Error('the session storage is broken'); for (const k of [].concat(key)) map.delete(k); }),
  });
  const storageArea = area(st.storage);
  const dnr = {
    getDynamicRules: () => gate('dnr.get', async () => { if (st.failGet) throw new Error('the read failed'); if (st.holdGet) await st.holdGet; return structuredClone(sortRules(st.rules.values())); }),
    updateDynamicRules: ({removeRuleIds = [], addRules = []}) => gate('dnr.update', async () => {
      if (st.failUpdate) throw new Error('the update failed');
      if (st.holdUpdate) await st.holdUpdate;
      for (const r of addRules) if ((r.condition.urlFilter || '').includes('REFUSED')) throw new Error(`Rule with id ${r.id} specifies an invalid value for the key "urlFilter".`);
      const next = new Map(st.rules);
      for (const id of removeRuleIds) next.delete(id);
      for (const r of addRules) {
        if (next.has(r.id)) throw new Error(`Rule with id ${r.id} does not have a unique ID.`);
        next.set(r.id, structuredClone(r));
      }
      st.rules.clear();
      for (const [id, r] of next) st.rules.set(id, r);      // atomic: all of it or nothing
    }),
    isRegexSupported: ({regex}) => gate('dnr.isRegexSupported', async () => regex.includes('TOOBIG') ? {isSupported: false, reason: 'memoryLimitExceeded'} : {isSupported: true}),
  };
  const chrome = {
    runtime: {id: 'blocker', getURL: name => 'chrome-extension://blocker/' + name, onMessage: {addListener: f => listeners.message.push(f)}, onInstalled: {addListener: f => listeners.installed.push(f)},
      onStartup: {addListener: f => listeners.startup.push(f)}},
    storage: {local: storageArea, session: area(st.session, true), onChanged: {addListener: f => listeners.changed.push(f)}},
    declarativeNetRequest: dnr,
  };
  const fetch = url => gate('fetch', async () => { probe.fetched.push(url); return {json: async () => structuredClone(files[url.split('/').pop()])}; });
  const context = {chrome, fetch, console: {warn: (...lines) => st.warnings.push(lines.join(' '))}, URL, JSON, Promise, Set, Map, Array, Object, Number, String, Boolean, Error, RegExp, Math};
  vm.createContext(context);
  vm.runInContext(SOURCE, context, {filename: 'service_worker.js'});
  // Waits without touching the worker's promise: like the browser's event dispatch, nothing here handles a rejection the worker leaves unhandled.
  const idle = async () => {
    for (let i = 0; i < 5; i++) await new Promise(resolve => setImmediate(resolve));       // a pass that starts after the session storage was read has begun by now
    for (let i = 0; i < 500; i++) { if (!vm.runInContext('running', context)) return; await new Promise(resolve => setImmediate(resolve)); }
    throw new Error('the worker did not go idle');
  };
  const fire = () => { for (const f of listeners.changed) f({[STATE_KEY]: {}}, 'local'); };
  const changed = async () => { fire(); await idle(); };
  return {probe, idle, changed, fire, listeners, context};
}

const ON = {adsAndTrackers: true, cookieBanners: true, sitesOff: []};
// what the browser's mirror writes: the state, the run that wrote it and the number of the write
const setState = (st, state) => { st.seq += 1; st.storage.set(STATE_KEY, {v: 1, ...state, session: 'testsession', seq: st.seq}); return st.seq; };
const installed = st => sortRules(st.rules.values());

// A fresh Profile: the worker installs what the switches say.
async function installFresh(state) {
  const st = stores();
  setState(st, state);
  const worker = startWorker(st);
  await worker.idle();
  return {st, worker};
}

function assertInPlace(st, state, message) {
  assert.deepEqual(installed(st), expected(state), message);
}

test('a new Profile gets every list its switches want, and the regular expression Chromium cannot run is left out and counted', async () => {
  const {st} = await installFresh(ON);
  assertInPlace(st, ON, 'every rule but the one it cannot run');
  assert.equal(st.storage.get(REPORT_KEY).regexLeftOut, 1);
  assert.equal(st.storage.get(REPORT_KEY).ruleErrors, 0);
  assert.equal(st.storage.get(REPORT_KEY).error, undefined);
});

test('switches: each list follows its switch, ads and trackers together', async () => {
  const {st, worker} = await installFresh(ON);
  for (const state of [{...ON, cookieBanners: false}, ON, {...ON, adsAndTrackers: false}, {...ON, cookieBanners: false, adsAndTrackers: true}, {adsAndTrackers: false, cookieBanners: false, sitesOff: []}, ON]) {
    setState(st, state);
    await worker.changed();
    assertInPlace(st, state, JSON.stringify(state));
    // the regular expression Chromium cannot run is in the trackers: counted while that list is in, and never forgotten by a pass that touched another list
    assert.equal(st.storage.get(REPORT_KEY).regexLeftOut, state.adsAndTrackers ? 1 : 0, JSON.stringify(state));
  }
});

test('sites: a site turned off is one rule, turned on again it is gone, and the rules of the lists stay', async () => {
  const {st, worker} = await installFresh(ON);
  const off = {...ON, sitesOff: ['a.example', 'b.example']};
  setState(st, off); await worker.changed(); assertInPlace(st, off);
  const one = {...ON, sitesOff: ['b.example']};
  setState(st, one); await worker.changed(); assertInPlace(st, one);
  setState(st, ON); await worker.changed(); assertInPlace(st, ON);
});

test('a pass that changes nothing makes no call that changes anything, and keeps what an earlier pass counted', async () => {
  const {st, worker} = await installFresh(ON);
  const before = structuredClone(st.storage.get(REPORT_KEY));
  assert.equal(before.regexLeftOut, 1);
  worker.probe.log.length = 0;
  setState(st, {...ON}); await worker.changed();                  // the same state written again
  assert.ok(!worker.probe.log.includes('dnr.update'), worker.probe.log.join(' '));
  assert.deepEqual(st.storage.get(REPORT_KEY), before, 'the counts of the install are kept, not overwritten with zeros');
  const later = startWorker(st);                                    // a later start of the worker: the same
  await later.idle();
  assert.deepEqual(st.storage.get(REPORT_KEY), before);
  assert.ok(!later.probe.log.includes('dnr.update'));
});

// ---- the interruption: the worker is dead from call k on, before or just after that call took effect

// From now on the k-th call of this worker (counted from the next one) is the one it dies at. Returns the worker.
function armCrash(worker, crash) {
  worker.probe.calls = 0;
  worker.probe.log.length = 0;
  worker.probe.crash = crash;
  return worker;
}

// Each scenario takes `crash` (null for a dry run that only counts) and returns the probe of the worker whose pass was interrupted.
const SCENARIOS = {
  'ads and trackers switched off, then on again': async (crash, restart = true) => {
    const {st, worker} = await installFresh(ON);
    setState(st, {...ON, adsAndTrackers: false});
    await armCrash(worker, crash).changed();
    setState(st, ON);                                  // the switch is turned back on and the worker starts afresh: its next start
    const next = startWorker(st, null, FILES, restart);
    await next.idle();
    assertInPlace(st, ON, `after ${JSON.stringify(crash)}`);
    return worker.probe;
  },
  'switched off, interrupted, stays off': async (crash, restart = true) => {
    const {st, worker} = await installFresh(ON);
    const off = {...ON, adsAndTrackers: false, cookieBanners: false};
    setState(st, off);
    await armCrash(worker, crash).changed();
    const next = startWorker(st, null, FILES, restart);
    await next.idle();
    assertInPlace(st, off, `after ${JSON.stringify(crash)}`);
    return worker.probe;
  },
  'switched on again, interrupted': async (crash, restart = true) => {
    const {st, worker} = await installFresh({adsAndTrackers: false, cookieBanners: false, sitesOff: []});
    setState(st, ON);
    await armCrash(worker, crash).changed();
    const next = startWorker(st, null, FILES, restart);
    await next.idle();
    assertInPlace(st, ON, `after ${JSON.stringify(crash)}`);
    return worker.probe;
  },
  'a site turned off, interrupted': async (crash, restart = true) => {
    const {st, worker} = await installFresh(ON);
    const state = {...ON, sitesOff: ['a.example']};
    setState(st, state);
    await armCrash(worker, crash).changed();
    const next = startWorker(st, null, FILES, restart);
    await next.idle();
    assertInPlace(st, state, `after ${JSON.stringify(crash)}`);
    return worker.probe;
  },
  // The sites-only pass, stopped at each of its calls with a flag that vouches already set, then the switch reversed before a worker wakes: the record is stale (it does not know
  // the exception the stopped pass installed), the new state is the record's, and a worker that trusted the flag would leave the exception installed.
  'a site turned off (applied alone), interrupted, then turned back on before a worker wakes': async (crash, restart = true) => {
    const {st, worker} = await installFresh(ON);
    assert.equal(st.session.get('crescentBlockingVerified'), true, 'a pass vouches before the change');
    setState(st, {...ON, sitesOff: ['a.example']});
    await armCrash(worker, crash).changed();
    setState(st, ON);                                                    // reversed before any worker wakes
    const next = startWorker(st, null, FILES, restart);
    await next.changed();                                                // the worker that wakes for the change
    assertInPlace(st, ON, `after ${JSON.stringify(crash)}`);
    return worker.probe;
  },
  // The same with a session storage that cannot be written (the flag cannot be cleared): the pass marks itself unverified before it changes anything, so that a pass stopped
  // before it says so itself leaves a mark and not only a flag that is still true.
  'a site turned off (applied alone) with a session storage that cannot be written, interrupted, then turned back on': async (crash, restart = true) => {
    const {st, worker} = await installFresh(ON);
    st.sessionBroken = true;                                             // the true flag of the earlier pass stands, and cannot be cleared
    setState(st, {...ON, sitesOff: ['a.example']});
    await armCrash(worker, crash).changed();
    st.sessionBroken = false;
    setState(st, ON);
    const next = startWorker(st, null, FILES, restart);
    await next.changed();
    assertInPlace(st, ON, `after ${JSON.stringify(crash)}`);
    return worker.probe;
  },
  // The recovery: a pass that finds the rules it wants already installed (the stopped pass installed them) must still rewrite the record from the installed rules, or it vouches
  // with a record that does not know the exception, and turning the site back on later is taken for "nothing to do".
  'a site turned off (applied alone), interrupted, a worker recovers, then it is turned back on': async (crash, restart = true) => {
    const {st, worker} = await installFresh(ON);
    setState(st, {...ON, sitesOff: ['a.example']});
    await armCrash(worker, crash).changed();
    const next = startWorker(st, null, FILES, restart);
    await next.changed();                                                // the worker that wakes: the state is unchanged, whatever was stopped is recovered
    setState(st, ON);                                                    // the person turns blocking back on
    await next.changed();
    assertInPlace(st, ON, `after ${JSON.stringify(crash)}`);
    return worker.probe;
  },
  // The same with the report unreadable while the pass runs (the mark must be written alone, not merged): a pass interrupted after it installed the exception leaves a mark
  // and not only the flag, so a worker that wakes after the switch was reversed does not take the record's "no sites" for the truth.
  'a site turned off (applied alone) with a broken session storage and an unreadable report, interrupted, then turned back on': async (crash, restart = true) => {
    const {st, worker} = await installFresh(ON);
    st.sessionBroken = true;
    st.failLocalGet.add('crescentBlockingReport');
    setState(st, {...ON, sitesOff: ['a.example']});
    await armCrash(worker, crash).changed();
    st.sessionBroken = false; st.failLocalGet.clear();
    setState(st, ON);
    const next = startWorker(st, null, FILES, restart);
    await next.changed();
    assertInPlace(st, ON, `after ${JSON.stringify(crash)}`);
    return worker.probe;
  },
  'a new Profile, interrupted while installing': async (crash, restart = true) => {
    const st = stores();
    setState(st, ON);
    const worker = startWorker(st, crash);
    await worker.idle();
    const next = startWorker(st, null, FILES, restart);
    await next.idle();
    assertInPlace(st, ON, `after ${JSON.stringify(crash)}`);
    return worker.probe;
  },
};

for (const [name, scenario] of Object.entries(SCENARIOS)) {
  // the new worker is the browser's next start (the session storage is empty), or a wake in the same browser session (it is as the stopped pass left it)
  for (const [how, restart] of [['a new browser start', true], ['a wake in the same browser session', false]]) {
    test(`interrupted at every call, before it and just after it, then ${how}: ${name}`, async () => {
      const dry = await scenario(null, restart);
      assert.ok(dry.calls >= 3, `a pass makes at least a read, a change and a record (${dry.calls} calls)`);
      for (let at = 1; at <= dry.calls; at++) {
        for (const when of ['before', 'after']) await scenario({at, when}, restart);
      }
      await new Promise(resolve => setImmediate(resolve));
      assert.deepEqual(unhandled.map(String), [], 'a stopped worker leaves no unhandled rejection');
    });
  }
}

test('a worker that wakes in the same browser session after a pass that ran to its end reads nothing back; the next browser start does', async () => {
  const {st} = await installFresh(ON);
  const woken = startWorker(st, null, FILES, false);
  await woken.idle();
  assert.ok(!woken.probe.log.includes('dnr.get'), woken.probe.log.join(' '));
  assert.ok(!woken.probe.log.includes('dnr.update'));
  const started = startWorker(st, null, FILES, true);
  await started.idle();
  assert.ok(started.probe.log.includes('dnr.get'), 'a browser start reads the installed rules back');
});

test('a switch change or a new list always has its pass, in the same browser session too', async () => {
  const {st, worker} = await installFresh(ON);
  setState(st, {...ON, adsAndTrackers: false});
  worker.probe.log.length = 0;
  await worker.changed();
  assert.ok(worker.probe.log.includes('dnr.get') && worker.probe.log.includes('dnr.update'), worker.probe.log.join(' '));
  assertInPlace(st, {...ON, adsAndTrackers: false});
});

test('the case that was found: the rules changed, the record did not (stopped right after updateDynamicRules), then the switch came back on', async () => {
  // a dry pass shows which call is the update
  const dry = await installFresh(ON);
  setState(dry.st, {...ON, adsAndTrackers: false});
  armCrash(dry.worker, null);
  await dry.worker.changed();
  const update = dry.worker.probe.log.indexOf('dnr.update') + 1;
  assert.ok(update > 0, dry.worker.probe.log.join(' '));
  // the same pass, stopped just after the update took effect
  const {st, worker} = await installFresh(ON);
  const off = {...ON, adsAndTrackers: false};
  setState(st, off);
  await armCrash(worker, {at: update, when: 'after'}).changed();
  assertInPlace(st, off);                                           // the ads and trackers are gone ...
  assert.equal(st.storage.get('crescentBlockingApplied').groups.ads.on, true, '... and the record still says they are in place');
  setState(st, ON);
  const next = startWorker(st);
  await next.idle();
  assertInPlace(st, ON, 'the worker did not believe a record that says the ads are in place: 1,794 of 14,870 rules, in the real lists, was the bug');
  assert.ok(next.probe.log.includes('dnr.update'));
});

test('what is installed is compared with what is required, not only counted: a rule swapped for another of the same list is put right', async () => {
  const {st} = await installFresh(ON);
  st.rules.delete(2);                                                // one of the ads gone ...
  st.rules.set(50, rule(50, {urlFilter: '||stray.example^'}));        // ... and another id in its range in its place: the same number of rules
  const worker = startWorker(st);
  await worker.idle();
  assertInPlace(st, ON, 'ads restored exactly');
});

test('a rule outside every range is not ours to keep, and an off list that is still installed is removed', async () => {
  const {st} = await installFresh({...ON, adsAndTrackers: false});
  st.rules.set(700000, rule(700000, {urlFilter: '||foreign.example^'}));
  st.rules.set(3, FIXTURE.ads[2]);                                   // an ad rule that should not be there with the switch off
  const worker = startWorker(st);
  await worker.idle();
  assertInPlace(st, {...ON, adsAndTrackers: false});
});

test('a site rule that is not what the list says is replaced', async () => {
  const state = {...ON, sitesOff: ['a.example']};
  const {st} = await installFresh(state);
  const wrong = structuredClone(st.rules.get(900001));
  wrong.condition.regexFilter = wrong.condition.regexFilter.replace('a\\.example', 'z\\.example');
  assert.notEqual(wrong.condition.regexFilter, st.rules.get(900001).condition.regexFilter);
  st.rules.set(900001, wrong);
  const worker = startWorker(st);
  await worker.idle();
  assertInPlace(st, state);
});

test('the record of an older version of the lists is not believed', async () => {
  const {st} = await installFresh(ON);
  const applied = structuredClone(st.storage.get('crescentBlockingApplied'));
  applied.version = 'older';
  st.storage.set('crescentBlockingApplied', applied);
  st.rules.delete(1);
  const worker = startWorker(st);
  await worker.idle();
  assertInPlace(st, ON);
});

test('a repair is counted, an ordinary switch is not', async () => {
  const {st, worker} = await installFresh(ON);
  setState(st, {...ON, adsAndTrackers: false});
  await worker.changed();
  assert.equal(st.storage.get(REPORT_KEY).repaired, 0, 'a switch is not a repair');
  setState(st, ON);
  st.rules.delete(200001);                                           // damage a list that the record says is in place
  await startWorker(st).idle();
  assertInPlace(st, ON);
  assert.equal(st.storage.get(REPORT_KEY).repaired, 1);
});

test('the worker asks for its own files and nothing else', async () => {
  const {worker} = await installFresh(ON);
  assert.ok(worker.probe.fetched.length >= 4);
  for (const url of worker.probe.fetched) assert.match(url, /^chrome-extension:\/\/blocker\/(lists-manifest|rules-[a-z-]+)\.json$/);
  assert.doesNotMatch(SOURCE, /XMLHttpRequest|WebSocket|sendBeacon|https?:\/\//);
});

test('a new version of the lists with the same ids and the same count replaces the old rules', async () => {
  const {st} = await installFresh(ON);
  const files = structuredClone(FILES);
  files['rules-ads.json'] = FIXTURE.ads.map(r => ({...r, condition: {urlFilter: r.condition.urlFilter.replace('ad', 'newad')}}));
  files['lists-manifest.json'].lists.find(entry => entry.name === 'ads').sha256 = 'h2-ads';
  const worker = startWorker(st, null, files);
  await worker.idle();
  assert.equal(st.rules.get(1).condition.urlFilter, '||newad1.example^');
  assert.equal(st.rules.get(100001).condition.urlFilter, '||tracker1.example^', 'the lists whose rules did not change are reinstalled as they were');
  assert.equal(installed(st).length, expected(ON).length);
});

test('a rule Chromium refuses is left out and counted, the rest of the list goes in, and a later pass keeps the count', async () => {
  const files = structuredClone(FILES);
  files['rules-cookie-banners.json'][1].condition.urlFilter = '||REFUSED.example^';
  const st = stores();
  setState(st, ON);
  const worker = startWorker(st, null, files);
  await worker.idle();
  assert.deepEqual(installed(st).map(r => r.id), expected(ON).map(r => r.id).filter(id => id !== 200002));
  assert.equal(st.storage.get(REPORT_KEY).ruleErrors, 1);
  assert.equal(st.storage.get(REPORT_KEY).error, undefined);
  setState(st, {...ON, sitesOff: ['a.example']});
  await worker.changed();                                          // another pass, which touches only the sites
  assert.equal(st.storage.get(REPORT_KEY).ruleErrors, 1, 'the count of the list is kept');
  assert.ok(st.rules.has(900001));
  assert.ok(!st.rules.has(200002));
});

// ---- a change of the list of sites is applied at once and acknowledged; the browser reloads a page only on the acknowledgment

const siteRuleId = 900001;
const lastAck = st => st.acks[st.acks.length - 1];

test('a change of the sites alone is applied with one call and no read of the installed rules, and is acknowledged with the state it applied', async () => {
  const {st, worker} = await installFresh(ON);
  worker.probe.log.length = 0;
  const state = {...ON, sitesOff: ['a.example']};
  const seq = setState(st, state);
  await worker.changed();
  assert.ok(worker.probe.log.includes('dnr.update'), worker.probe.log.join(' '));
  assert.ok(!worker.probe.log.includes('dnr.get'), 'the 15,000 rules are not read back for a site: ' + worker.probe.log.join(' '));
  assertInPlace(st, state);
  assert.deepEqual({session: lastAck(st).session, seq: lastAck(st).seq}, {session: 'testsession', seq});
  assert.ok(lastAck(st).rules.includes(siteRuleId), 'the rule was installed when the acknowledgment was written');
});

test('turning blocking back on for a site: its exception is gone before the acknowledgment, even while the read of the installed rules is held', async () => {
  const state = {...ON, sitesOff: ['a.example']};
  const {st, worker} = await installFresh(state);                       // blocking is off for a.example: its exception is installed
  assert.ok(st.rules.has(siteRuleId));
  st.holdGet = new Promise(() => {});                                    // a read of the installed rules that never comes back (the review's probe held it for 940 ms)
  const seq = setState(st, ON);                                          // the person turns it back on
  await worker.changed();
  assert.ok(!st.rules.has(siteRuleId), 'the exception is removed without the read');
  const ack = st.acks.find(a => a.seq === seq);
  assert.ok(ack, 'the change is acknowledged');
  assert.ok(!ack.rules.includes(siteRuleId), 'when the acknowledgment was written the exception was already gone');
});

test('when the rules must be read first (a pass that vouches is missing), the acknowledgment still comes only after the rules changed', async () => {
  const {st} = await installFresh({...ON, sitesOff: ['a.example']});
  const worker = startWorker(st, null, FILES, false);
  await worker.idle();
  st.session.set('crescentBlockingVerified', false);                     // no pass vouches for the rules just now (one was stopped): the change cannot be applied alone
  st.acks.length = 0;
  let release;
  st.holdGet = new Promise(resolve => { release = resolve; });
  const seq = setState(st, ON);
  worker.fire();
  for (let i = 0; i < 20; i++) await new Promise(resolve => setImmediate(resolve));
  assert.ok(!st.acks.some(a => a.seq === seq), 'no acknowledgment while the read is held');
  assert.ok(st.rules.has(siteRuleId), 'and the exception is still there');
  release();
  await worker.idle();
  const ack = st.acks.find(a => a.seq === seq);
  assert.ok(ack && !ack.rules.includes(siteRuleId), 'acknowledged after the exception was removed');
});

test('a change reversed while the first is still pending converges, and acknowledgments never name a state the rules do not match', async () => {
  const {st, worker} = await installFresh(ON);
  let release;
  st.holdUpdate = new Promise(resolve => { release = resolve; });
  const first = setState(st, {...ON, sitesOff: ['a.example']});
  worker.fire();
  for (let i = 0; i < 20; i++) await new Promise(resolve => setImmediate(resolve));
  const second = setState(st, ON);                                       // reversed before the first update has taken effect
  worker.fire();
  release();
  st.holdUpdate = null;
  await worker.idle();
  assertInPlace(st, ON);
  const acks = st.acks.filter(a => a.seq === first || a.seq === second);
  assert.deepEqual(acks.map(a => a.seq), [first, second], 'each change acknowledged, in order');
  assert.ok(acks[0].rules.includes(siteRuleId), 'the first was acknowledged with its rule installed');
  assert.ok(!acks[1].rules.includes(siteRuleId), 'the second with it removed');
});

test('a change that could not be applied is not acknowledged and says what failed (counts and a line, nothing else)', async () => {
  const {st, worker} = await installFresh(ON);
  const before = st.acks.length;
  st.failUpdate = true;
  const seq = setState(st, {...ON, sitesOff: ['a.example']});
  await worker.changed();
  assert.ok(!st.acks.slice(before).some(a => a.seq === seq), 'no acknowledgment: the browser must not reload');
  assert.ok(st.storage.get(REPORT_KEY).error, JSON.stringify(st.storage.get(REPORT_KEY)));
  st.failUpdate = false;
  setState(st, {...ON, sitesOff: ['a.example']});
  await worker.changed();                                                // the next change is applied, and the error is gone
  assertInPlace(st, {...ON, sitesOff: ['a.example']});
  assert.equal(st.storage.get(REPORT_KEY).error, undefined);
});

test('a pass that ran to its end replaces the error of an earlier one, and a read that failed is run again by the next start', async () => {
  const {st} = await installFresh(ON);
  st.failGet = true;
  const failed = startWorker(st);                                        // a browser start whose read of the rules fails
  await failed.idle();
  assert.ok(st.storage.get(REPORT_KEY).error, 'the failure is reported');
  assert.equal(st.session.get('crescentBlockingVerified'), false, 'and the pass does not vouch');
  st.failGet = false;
  const next = startWorker(st);                                          // the next start reads it
  await next.idle();
  assert.equal(st.storage.get(REPORT_KEY).error, undefined, 'the old error does not stay');
  assert.equal(st.storage.get(REPORT_KEY).regexLeftOut, 1);
  assert.equal(st.session.get('crescentBlockingVerified'), true);
});

test('a block replaced by an allow under the same rule id is put right at the next start (the fingerprint covers what a rule does, not only its id)', async () => {
  const {st} = await installFresh(ON);
  const changed = structuredClone(st.rules.get(1));
  changed.action = {type: 'allow'};
  st.rules.set(1, changed);
  const started = startWorker(st);
  await started.idle();
  assertInPlace(st, ON);
  assert.equal(st.storage.get(REPORT_KEY).repaired, 1);
  const condition = structuredClone(st.rules.get(2));
  condition.condition = {urlFilter: '||somewhere-else.example^'};      // the same id and action, another address
  st.rules.set(2, condition);
  await startWorker(st).idle();
  assertInPlace(st, ON);
});

test('a verification flag that cannot be cleared is logged, and the pass does not vouch', async () => {
  const {st} = await installFresh(ON);
  st.sessionBroken = true;
  st.session.clear();
  const worker = startWorker(st);
  await worker.idle();
  assert.ok(st.warnings.some(w => /could not be cleared/.test(w)), st.warnings.join(' | '));
  assert.equal(st.storage.get(REPORT_KEY).unverified, true);
  assert.ok(!st.session.has('crescentBlockingVerified'));
  assertInPlace(st, ON);                                                 // the rules themselves were still checked and are right
  assert.ok(st.warnings.every(w => !/example|http/.test(w)), 'a log line carries no host or address');
});

test('the sites-only pass clears the flag before it changes the rules and sets it only after the record and the acknowledgment', async () => {
  const {st, worker} = await installFresh(ON);
  worker.probe.log.length = 0;
  const seen = [];
  const set = st.session.set.bind(st.session);
  st.session.set = (k, v) => { seen.push([k, v, st.rules.has(siteRuleId), st.acks.length]); return set(k, v); };
  setState(st, {...ON, sitesOff: ['a.example']});
  const acksBefore = st.acks.length;
  await worker.changed();
  assert.deepEqual(seen.map(([k, v]) => [k, v]), [['crescentBlockingVerified', false], ['crescentBlockingVerified', true]]);
  assert.equal(seen[0][2], false, 'cleared before the exception was installed');
  assert.equal(seen[0][3], acksBefore, 'and before the acknowledgment');
  assert.equal(seen[1][2], true, 'set again after it was');
  assert.equal(seen[1][3], acksBefore + 1, 'and after the acknowledgment');
});

test('a flag that cannot be cleared (the session storage failing) does not leave an earlier pass\'s word standing: the sites-only pass marks itself unverified, and the next wake reads the rules back', async () => {
  const {st, worker} = await installFresh(ON);
  assert.equal(st.session.get('crescentBlockingVerified'), true, 'a true flag stands from the earlier pass');
  st.sessionBroken = true;
  const state = {...ON, sitesOff: ['a.example']};
  const seq = setState(st, state);
  await worker.changed();
  assert.equal(st.session.get('crescentBlockingVerified'), true, 'the flag could not be touched');
  assert.equal(st.storage.get(REPORT_KEY).unverified, true, 'the pass says it is unverified');
  assertInPlace(st, state);
  assert.ok(st.acks.some(a => a.seq === seq), 'the person\'s change was applied and acknowledged all the same');
  assert.ok(st.warnings.some(w => /could not be cleared/.test(w)));
  st.sessionBroken = false;
  const woken = startWorker(st, null, FILES, false);                      // a wake in the same browser session, the stale flag still true
  await woken.idle();
  assert.ok(woken.probe.log.includes('dnr.get'), 'it reads the rules back: ' + woken.probe.log.join(' '));
  assert.equal(st.storage.get(REPORT_KEY).unverified, undefined, 'and the mark is gone once a pass ran to its end');
  assert.equal(st.session.get('crescentBlockingVerified'), true);
});

test('a worker that cannot clear the flag does not apply the next change alone either', async () => {
  const {st, worker} = await installFresh(ON);
  st.sessionBroken = true;
  setState(st, {...ON, sitesOff: ['a.example']});
  await worker.changed();
  worker.probe.log.length = 0;
  setState(st, ON);
  await worker.changed();                                                 // the same worker: it knows it cannot vouch
  assert.ok(worker.probe.log.includes('dnr.get'), 'a full pass: ' + worker.probe.log.join(' '));
  assertInPlace(st, ON);
});

test('a worker that could not clear the flag remembers it even if the mark in the report is rewritten', async () => {
  const {st, worker} = await installFresh(ON);
  st.sessionBroken = true;
  setState(st, {...ON, sitesOff: ['a.example']});
  await worker.changed();
  const report = structuredClone(st.storage.get(REPORT_KEY));
  delete report.unverified;
  st.storage.set(REPORT_KEY, report);                                    // nothing but this worker's memory says the flag cannot be believed now
  worker.probe.log.length = 0;
  setState(st, ON);
  await worker.changed();
  assert.ok(worker.probe.log.includes('dnr.get'), 'a full pass: ' + worker.probe.log.join(' '));
  assertInPlace(st, ON);
});

test('a recovery that finds its rules installed rewrites the record from them: the record says the site is off, and turning it back on removes the exception', async () => {
  const {st, worker} = await installFresh(ON);
  // the stopped pass: the exception installed, the record not written
  const state = {...ON, sitesOff: ['a.example']};
  setState(st, state);
  st.failLocalSet.add('crescentBlockingApplied');                        // the record write of the sites-only pass fails: the rules are changed, the record is not
  await worker.changed();
  st.failLocalSet.clear();
  assertInPlace(st, state);
  assert.deepEqual(st.storage.get('crescentBlockingApplied').sites, [], 'the record is stale: it does not know the exception');
  const recovered = startWorker(st, null, FILES, false);                 // a worker that wakes: it reads the rules back and finds what it wants
  await recovered.changed();
  assert.deepEqual(st.storage.get('crescentBlockingApplied').sites, ['a.example'], 'the record now says what is installed');
  setState(st, ON);
  await recovered.changed();
  assertInPlace(st, ON);
});

test('a pass that fails, with the flag and the record unwritable and the report unreadable, leaves "unverified" next to its error, and a restarted worker does not believe the flag', async () => {
  const {st, worker} = await installFresh(ON);
  assert.equal(st.session.get('crescentBlockingVerified'), true, 'a true flag stands from the earlier pass');
  st.sessionBroken = true;                                               // the flag cannot be cleared
  st.failLocalSet.add('crescentBlockingApplied');                        // the record cannot be written
  st.failLocalGet.add('crescentBlockingReport');                         // and the report cannot be read (the fallback of the mark)
  setState(st, {...ON, cookieBanners: false});                           // a change that needs a full pass
  await worker.changed();
  assert.equal(st.storage.get(REPORT_KEY).unverified, true, 'the error report is marked unverified, not an error alone');
  assert.ok(st.storage.get(REPORT_KEY).error, 'and says what failed');
  assert.equal(st.session.get('crescentBlockingVerified'), true, 'the flag stands (it could not be touched)');
  st.sessionBroken = false; st.failLocalSet.clear(); st.failLocalGet.clear();
  const restarted = startWorker(st, null, FILES, false);                 // a worker that starts later in the same session
  await restarted.idle();
  assert.ok(restarted.probe.log.includes('dnr.get'), 'it reads the rules back: ' + restarted.probe.log.join(' '));
  assert.equal(st.storage.get(REPORT_KEY).unverified, undefined);
  assertInPlace(st, {...ON, cookieBanners: false});
});

test('a failed pass is remembered by the worker that ran it, even if the mark cannot be written anywhere', async () => {
  const {st, worker} = await installFresh(ON);
  st.sessionBroken = true;
  st.failLocalSet.add('crescentBlockingReport');
  st.failLocalSet.add('crescentBlockingApplied');
  setState(st, {...ON, cookieBanners: false});
  await worker.changed();
  assert.ok(st.warnings.some(w => /could not be cleared|marked as unverified/.test(w)), st.warnings.join(' | '));
  st.failLocalSet.clear(); st.sessionBroken = false;
  worker.probe.log.length = 0;
  setState(st, ON);
  await worker.changed();                                                // the same worker: it knows it cannot believe the flag
  assert.ok(worker.probe.log.includes('dnr.get'), 'a full pass: ' + worker.probe.log.join(' '));
  assertInPlace(st, ON);
});

test('a worker whose pass failed remembers it even if the mark in the report is rewritten', async () => {
  const {st, worker} = await installFresh(ON);
  st.failLocalSet.add('crescentBlockingApplied');                        // the record cannot be written: the pass fails
  setState(st, {...ON, cookieBanners: false});
  await worker.changed();
  assert.equal(st.storage.get(REPORT_KEY).unverified, true);
  st.failLocalSet.clear();
  const report = structuredClone(st.storage.get(REPORT_KEY));
  delete report.unverified;
  st.storage.set(REPORT_KEY, report);                                    // only this worker's memory says the flag cannot be believed now
  st.session.set('crescentBlockingVerified', true);                      // and a flag that vouches stands
  worker.probe.log.length = 0;
  setState(st, ON);
  await worker.changed();
  assert.ok(worker.probe.log.includes('dnr.get'), 'a full pass: ' + worker.probe.log.join(' '));
  assertInPlace(st, ON);
});
