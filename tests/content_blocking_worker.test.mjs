// Copyright 2026 Crescent Authors. MIT License.
// The rules of the built-in blocker's service worker (chromium/crescent/content_blocking/extension/service_worker.js) that keep its declarativeNetRequest rules equal to what
// the browser's switches and the Profile's list of sites require, run against an in-memory chrome.storage and declarativeNetRequest (updateDynamicRules is atomic, as
// Chromium's is; getDynamicRules returns what is installed; isRegexSupported says no to an expression that is too big).
//
// The thing being tested: the installed rules are the truth. A worker that is stopped between changing the rules and recording that it did (a quit, an idle stop) must
// not believe its old record afterwards. "Interrupted" here means the worker is dead from the k-th call of a pass on (every later call fails, so it cannot even report
// the failure), either before that call took effect or just after; a new worker then starts on the same storage and rules, as the browser does at its next start.
//
// The same worker also keeps the cookie-banner hiding index that pages read instead of asking it (the "hiding index" of service_worker.js): when it is written, in what order,
// when it is rewritten, and that a worker stopped anywhere in a write leaves no index that is not complete. What a page does with it is in content_blocking_script.test.mjs.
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
function stores() { return {sortKeys: false, holdLocalSet: null, writing: false, violations: [], sessionReads: 0, compareReads: 0, holdGetResult: null, garbleTableInComparison: false, clock: 1_700_000_000_000, storage: new Map(), session: new Map(), rules: new Map(), acks: [], ops: [], warnings: [], seq: 0, holdGet: null, holdUpdate: null, failGet: false, failUpdate: false, sessionBroken: false, failLocalSet: new Set(), failLocalGet: new Set(), failLocalRemove: new Set(), holdIndexCheck: null}; }

// What the browser hands back: a dictionary comes with its keys in order (a base::Value keeps them sorted), whatever order they were written in.
const sortedKeys = value => (Array.isArray(value) ? value.map(sortedKeys) : value && typeof value === 'object' ? Object.fromEntries(Object.keys(value).sort().map(k => [k, sortedKeys(value[k])])) : value);

const sortRules = rules => [...rules].sort((a, b) => a.id - b.id);

// The rules the switches and the list of sites require, worked out here and not by the worker.
function expected(state) {
  const out = [];
  if (state.adsAndTrackers) out.push(...FIXTURE.ads, ...FIXTURE.trackers.filter(r => !r.condition.regexFilter));
  if (state.cookieBanners) out.push(...FIXTURE['cookie-banners']);
  state.sitesOff.forEach((host, i) => out.push({id: 900001 + i, priority: 10, action: {type: 'allowAllRequests'},
    condition: {regexFilter: '^https?://(' + ((state.narrowSites ?? state.sitesOff).includes(host) ? 'www' : '[^/:@]+') + '\\.)?' + host.replace(/\./g, '\\.') + '(:[0-9]+)?([/?#]|$)', resourceTypes: ['main_frame']}}));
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
      const clone = v => (st.sortKeys && !isSession ? sortedKeys(structuredClone(v)) : structuredClone(v));
      if (key === null) return Object.fromEntries([...map].map(([k, v]) => [k, clone(v)]));
      if (!isSession && [].concat(key).some(k => st.failLocalGet.has(k))) throw new Error('a read failed');
      if (isSession && [].concat(key).includes('crescentHidingRetry')) st.sessionReads += 1;
      if (!isSession && st.writing && [].concat(key).some(k => k.startsWith('ch:s:') || k.startsWith('ch:t:'))) st.violations.push([].concat(key));   // the keys of a page, read while the index is being written
      if (!isSession && [].concat(key).some(k => k.startsWith('ch:s:') || k.startsWith('ch:t:'))) st.compareReads += 1;
      const out = {}; for (const k of [].concat(key)) if (map.has(k)) out[k] = clone(map.get(k));
      if (!isSession && st.garbleTableInComparison && [].concat(key).some(k => k.startsWith('ch:s:'))) for (const k of Object.keys(out)) if (k.startsWith('ch:x:')) out[k] = {l: 'junk', d: {}};   // only the read that compares the keys of a page sees it
      if (!isSession && st.holdGetResult && [].concat(key).some(k => k.startsWith('ch:s:'))) { const hold = st.holdGetResult; st.holdGetResult = null; await hold; }   // the answer is what was there when it was asked
      if (!isSession && st.holdIndexCheck && [].concat(key).includes('ch:i') && [].concat(key).includes('ch:x:0')) { const hold = st.holdIndexCheck; st.holdIndexCheck = null; await hold; }   // the worker's own check of the index, held
      return out;
    }),
    getKeys: () => gate('storage.getKeys', async () => [...map.keys()]),
    set: values => gate('storage.set', async () => {
      if (isSession && st.sessionBroken) throw new Error('the session storage is broken');
      if (!isSession && Object.keys(values).some(k => st.failLocalSet.has(k))) throw new Error('a write failed');
      if (!isSession && st.holdLocalSet && Object.keys(values).some(k => k.startsWith('ch:'))) await st.holdLocalSet;
      if (!isSession) st.ops.push({op: 'set', keys: Object.keys(values)});
      if (!isSession && Object.keys(values).includes('ch:i')) st.writing = false;
      for (const [k, v] of Object.entries(values)) {
        map.set(k, structuredClone(v));
        if (!isSession && k === 'crescentBlockingAck') st.acks.push({session: v.session, seq: v.seq, rules: [...st.rules.keys()].sort((a, b) => a - b)});
      }
    }),
    remove: key => gate('storage.remove', async () => {
      if (isSession && st.sessionBroken) throw new Error('the session storage is broken');
      if (!isSession && [].concat(key).some(k => st.failLocalRemove.has(k))) throw new Error('a removal failed');
      if (!isSession) st.ops.push({op: 'remove', keys: [].concat(key)});
      if (!isSession && [].concat(key).includes('ch:i')) st.writing = true;
      for (const k of [].concat(key)) map.delete(k);
    }),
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
  const context = {chrome, fetch, console: {warn: (...lines) => st.warnings.push(lines.join(' '))}, Date: {now: () => st.clock}, URL, JSON, Promise, Set, Map, Array, Object, Number, String, Boolean, Error, RegExp, Math};
  vm.createContext(context);
  vm.runInContext(SOURCE, context, {filename: 'service_worker.js'});
  // Waits without touching the worker's promise: like the browser's event dispatch, nothing here handles a rejection the worker leaves unhandled.
  const idle = async () => {
    for (let i = 0; i < 5; i++) await new Promise(resolve => setImmediate(resolve));       // a pass that starts after the session storage was read has begun by now
    for (let i = 0; i < 500; i++) { if (!vm.runInContext('running || indexing', context)) return; await new Promise(resolve => setImmediate(resolve)); }
    throw new Error('the worker did not go idle');
  };
  const fire = () => { for (const f of listeners.changed) f({[STATE_KEY]: {}}, 'local'); };
  const changed = async () => { fire(); await idle(); };
  return {probe, idle, changed, fire, listeners, context};
}

const ON = {adsAndTrackers: true, cookieBanners: true, sitesOff: [], narrowSites: []};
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
  const off = {...ON, sitesOff: ['a.example', 'b.example'], narrowSites: ['b.example']};
  setState(st, off); await worker.changed(); assertInPlace(st, off);
  const one = {...ON, sitesOff: ['b.example']};
  setState(st, one); await worker.changed(); assertInPlace(st, one);
  setState(st, ON); await worker.changed(); assertInPlace(st, ON);
});

test('an upgrade from before narrowSites lets nothing more through, and a change of narrowSites alone is applied before it is acknowledged', async () => {
  const sitesOff = ['example.com', 'gov.uk'];
  const old = {...ON, sitesOff, narrowSites: undefined};         // what the older browser wrote, and is still there when this worker starts
  const {st, worker} = await installFresh(old);
  assert.equal(st.storage.get('crescentBlocking').narrowSites, undefined);
  const covers = host => installed(st).some(r => r.id >= 900001 && new RegExp(r.condition.regexFilter).test(`https://${host}/`));
  assert.ok(covers('gov.uk') && covers('www.gov.uk') && !covers('service.gov.uk') && !covers('shop.example.com'));
  setState(st, {...ON, sitesOff, narrowSites: ['gov.uk']});      // then this browser writes its own: the same sites and switches
  await worker.changed();
  assert.ok(covers('www.gov.uk') && !covers('service.gov.uk') && covers('shop.example.com'));
  assert.equal(st.acks.at(-1).seq, st.seq);
  setState(st, {...ON, sitesOff, narrowSites: []});
  await startWorker(st, null, FILES, false).idle();              // a worker that wakes in the same browser session
  assert.ok(covers('service.gov.uk'), 'seen on a wake too');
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
  for (const url of worker.probe.fetched) assert.match(url, /^chrome-extension:\/\/blocker\/(lists-manifest|rules-[a-z-]+|hiding-cookie-banners)\.json$/);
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

// ---- the hiding index: what pages read instead of asking the worker

const INDEX_KEY = 'ch:i';
const HIDING = {
  noHiding: ['nohide.example'], noGeneric: ['plain.example'], genericAlways: ['.always-a', '#always-b'],
  sites: {'site.example': ['#site-banner', '.site-wide'], 'sub.site.example': ['#sub-only'], 'both.example': ['#both']},
  exceptions: {'site.example': ['#onetrust'], 'excepted.example': ['.x-one', '.x-two'], 'both.example': ['#nope']},
  genericByToken: {'#cookies': ['#cookies', 'div#cookies'], '.consent': ['.consent', 'p.consent'], '#onetrust': ['#onetrust']},
};
const filesWith = (hiding, sha = 'h-hiding', sequence = 1) => {
  const files = structuredClone(FILES);
  files['hiding-cookie-banners.json'] = structuredClone(hiding);
  files['lists-manifest.json'].sequence = sequence;
  files['lists-manifest.json'].lists.find(entry => entry.name === 'cookie-banners-hiding').sha256 = sha;
  return files;
};
const hidingKeys = st => [...st.storage.keys()].filter(k => k.startsWith('ch:')).sort();
// Which of the 64 tables a domain's exceptions are in, worked out here and not by the extension.
const xKey = domain => 'ch:x:' + [...domain].reduce((hash, c) => (hash * 31 + c.charCodeAt(0)) % 2 ** 32, 0) % 64;
const X_KEYS = Array.from({length: 64}, (_, n) => 'ch:x:' + n);
// `count` domains whose exceptions are in one table.
const together = count => Array.from({length: 2000}, (_, i) => `t${i}.example`).filter(d => xKey(d) === xKey('t0.example')).slice(0, count);
// What the index must hold for HIDING, worked out here and not by the worker.
const EXPECTED_KEYS = {
  'ch:g': {a: ['.always-a', '#always-b'], h: ['nohide.example'], n: ['plain.example']},
  ...Object.fromEntries(X_KEYS.map(k => [k, {l: [], d: {}}])),
  [xKey('site.example')]: {l: [['#onetrust']], d: {'site.example': 0}},
  [xKey('excepted.example')]: {l: [['.x-one', '.x-two']], d: {'excepted.example': 0}},
  [xKey('both.example')]: {l: [['#nope']], d: {'both.example': 0}},
  'ch:s:site.example': {s: ['#site-banner', '.site-wide']},
  'ch:s:sub.site.example': {s: ['#sub-only']},
  'ch:s:both.example': {s: ['#both']},
  'ch:t:#cookies': ['#cookies', 'div#cookies'], 'ch:t:.consent': ['.consent', 'p.consent'], 'ch:t:#onetrust': ['#onetrust'],
};
const VERSION = 'ch3:1:h-hiding';
const writtenIndex = st => ({...Object.fromEntries(hidingKeys(st).map(k => [k, st.storage.get(k)]))});
const message = (worker, body, url = 'https://site.example/') => new Promise(resolve => {
  const kept = worker.listeners.message[0](body, {id: 'blocker', tab: {}, frameId: 0, url}, reply => resolve(JSON.parse(JSON.stringify(reply))));   // across the vm's realm
  assert.equal(kept, true, 'the worker answers the message');
});

test('a new Profile gets the hiding index: one key for each domain and token, the generic data, the exceptions, and the index with the list version and format', async () => {
  const st = stores();
  setState(st, ON);
  const worker = startWorker(st, null, filesWith(HIDING));
  await worker.idle();
  assert.deepEqual(writtenIndex(st), {...EXPECTED_KEYS, [INDEX_KEY]: {format: 'ch3', version: VERSION, sites: 3, tokens: 3}});
  assert.equal(worker.probe.fetched.filter(u => u.endsWith('hiding-cookie-banners.json')).length, 1, 'the list is parsed once, to write it');
});

test('the index is written in the order that makes a half-written one unreadable: the index key first removed, then the data, then the index last', async () => {
  const st = stores();
  setState(st, ON);
  const worker = startWorker(st, null, filesWith(HIDING));
  await worker.idle();
  const ops = st.ops.filter(o => o.keys.some(k => k.startsWith('ch:')));
  assert.deepEqual(ops[0], {op: 'remove', keys: [INDEX_KEY]});
  assert.deepEqual(ops[ops.length - 1], {op: 'set', keys: [INDEX_KEY]});
  for (const o of ops.slice(1, -1)) assert.ok(!o.keys.includes(INDEX_KEY));
});

test('a long list is written in chunks of at most 1000 keys, and the index is still last', async () => {
  const big = structuredClone(HIDING);
  for (let i = 0; i < 2500; i++) big.sites[`d${i}.example`] = [`#d${i}`];
  const st = stores();
  setState(st, ON);
  await startWorker(st, null, filesWith(big)).idle();
  const sets = st.ops.filter(o => o.op === 'set' && o.keys.some(k => k.startsWith('ch:')));
  assert.ok(sets.length >= 4, String(sets.length));
  for (const o of sets) assert.ok(o.keys.length <= 1000);
  assert.deepEqual(sets[sets.length - 1].keys, [INDEX_KEY]);
  assert.equal(st.storage.get(INDEX_KEY).sites, 2503);
  assert.deepEqual(st.storage.get('ch:s:d2499.example'), {s: ['#d2499']});
});

test('an index that is there as it should be is neither parsed nor written again, at a start or at a wake', async () => {
  const st = stores();
  setState(st, ON);
  await startWorker(st, null, filesWith(HIDING)).idle();
  for (const restart of [true, false]) {
    st.ops.length = 0;
    const again = startWorker(st, null, filesWith(HIDING), restart);
    await again.idle();
    assert.deepEqual(again.probe.fetched.filter(u => u.endsWith('hiding-cookie-banners.json')), [], 'the list is not read');
    assert.deepEqual(st.ops.filter(o => o.keys.some(k => k.startsWith('ch:'))), [], 'nothing of the index is written');
  }
});

test('a new version of the list rewrites the index: the new keys are in, the keys of the old list that are gone are removed, the index names the new version', async () => {
  const st = stores();
  setState(st, ON);
  await startWorker(st, null, filesWith(HIDING)).idle();
  const next = structuredClone(HIDING);
  delete next.sites['sub.site.example'];                                  // a domain that left the list
  delete next.genericByToken['.consent'];                                 // a token that left it
  next.sites['new.example'] = ['#new'];
  next.genericByToken['#fresh'] = ['#fresh'];
  st.ops.length = 0;
  await startWorker(st, null, filesWith(next, 'h2-hiding', 2)).idle();
  const keys = hidingKeys(st);
  assert.ok(!keys.includes('ch:s:sub.site.example') && !keys.includes('ch:t:.consent'), keys.join(' '));
  assert.deepEqual(st.storage.get('ch:s:new.example'), {s: ['#new']});
  assert.deepEqual(st.storage.get('ch:t:#fresh'), ['#fresh']);
  assert.deepEqual(st.storage.get(INDEX_KEY), {format: 'ch3', version: 'ch3:2:h2-hiding', sites: 3, tokens: 3});
  const ops = st.ops.filter(o => o.keys.some(k => k.startsWith('ch:')));
  assert.deepEqual(ops[0], {op: 'remove', keys: [INDEX_KEY]});
  assert.deepEqual(ops[ops.length - 1], {op: 'set', keys: [INDEX_KEY]});
});

test('the update event of the extension (a new version of the lists restarts the worker) is enough: the same files with the same hash are not rewritten', async () => {
  const st = stores();
  setState(st, ON);
  const first = startWorker(st, null, filesWith(HIDING));
  await first.idle();
  st.ops.length = 0;
  for (const f of first.listeners.installed) f({reason: 'update'});
  await first.idle();
  assert.deepEqual(st.ops.filter(o => o.keys.some(k => k.startsWith('ch:'))), []);
});

test('the list changing in its hash alone, or in its sequence alone, is a new version: the index is rewritten', async () => {
  const st = stores();
  setState(st, ON);
  await startWorker(st, null, filesWith(HIDING)).idle();
  await startWorker(st, null, filesWith(HIDING, 'h2-hiding', 1)).idle();
  assert.equal(st.storage.get(INDEX_KEY).version, 'ch3:1:h2-hiding');
  await startWorker(st, null, filesWith(HIDING, 'h2-hiding', 2)).idle();
  assert.equal(st.storage.get(INDEX_KEY).version, 'ch3:2:h2-hiding');
});

test('the install event of the extension writes the index that is missing, in a worker that is already awake', async () => {
  const st = stores();
  setState(st, ON);
  const worker = startWorker(st, null, filesWith(HIDING));
  await worker.idle();
  st.storage.delete(INDEX_KEY);
  for (const f of worker.listeners.installed) f({reason: 'update'});
  await worker.idle();
  assert.equal(st.storage.get(INDEX_KEY).version, VERSION);
  st.storage.delete(INDEX_KEY);
  for (const f of worker.listeners.startup) f();
  await worker.idle();
  assert.equal(st.storage.get(INDEX_KEY).version, VERSION, 'and so does the start of the browser');
});

test('a format bump rewrites the index: an index of another format is not believed, with the list version unchanged', async () => {
  const st = stores();
  setState(st, ON);
  await startWorker(st, null, filesWith(HIDING)).idle();
  st.storage.set(INDEX_KEY, {format: 'ch0', version: VERSION, sites: 3, tokens: 3});
  st.storage.set('ch:s:old-format-only.example', {s: ['#old']});
  const worker = startWorker(st, null, filesWith(HIDING));
  await worker.idle();
  assert.deepEqual(st.storage.get(INDEX_KEY), {format: 'ch3', version: VERSION, sites: 3, tokens: 3});
  assert.ok(!st.storage.has('ch:s:old-format-only.example'), 'a key the format no longer has is removed');
  assert.deepEqual(writtenIndex(st), {...EXPECTED_KEYS, [INDEX_KEY]: st.storage.get(INDEX_KEY)});
});

test('a missing or damaged index is written again: no index, an index that is not a record, no generic key, a generic key that is not one', async () => {
  for (const damage of [st => st.storage.delete(INDEX_KEY), st => st.storage.set(INDEX_KEY, 'garbage'), st => st.storage.set(INDEX_KEY, null),
    st => st.storage.delete('ch:g'), st => st.storage.set('ch:g', {a: 'x'}), st => st.storage.set(INDEX_KEY, {format: 'ch3', version: 'older', sites: 1, tokens: 1})]) {
    const st = stores();
    setState(st, ON);
    await startWorker(st, null, filesWith(HIDING)).idle();
    damage(st);
    await startWorker(st, null, filesWith(HIDING)).idle();
    assert.deepEqual(writtenIndex(st), {...EXPECTED_KEYS, [INDEX_KEY]: {format: 'ch3', version: VERSION, sites: 3, tokens: 3}}, String(damage));
  }
});

test('a worker stopped at any call of the index write leaves no index that is not complete, and the next worker finishes it', async () => {
  const run = async crash => {
    const st = stores();
    setState(st, ON);
    const stale = structuredClone(HIDING);
    stale.sites['old.example'] = ['#old'];
    await startWorker(st, null, filesWith(stale, 'h0-hiding', 0)).idle();       // an older list is in place
    st.storage.delete('crescentBlockingApplied');                               // (a pass is not what is tested here)
    const worker = startWorker(st, crash, filesWith(HIDING));
    await worker.idle();
    // whatever the worker left: an index, if there is one, is the new one and every key it names is there; the old list's keys do not stand next to a new index
    const index = st.storage.get(INDEX_KEY);
    if (index && index.version === VERSION) assert.deepEqual(writtenIndex(st), {...EXPECTED_KEYS, [INDEX_KEY]: index}, JSON.stringify(crash));
    else assert.ok(!index || index.version === 'ch3:0:h0-hiding', JSON.stringify(crash));
    const next = startWorker(st, null, filesWith(HIDING));
    await next.idle();
    assert.deepEqual(writtenIndex(st), {...EXPECTED_KEYS, [INDEX_KEY]: {format: 'ch3', version: VERSION, sites: 3, tokens: 3}}, `after ${JSON.stringify(crash)}`);
    return worker.probe.calls;
  };
  const calls = await run(null);
  assert.ok(calls >= 10, String(calls));
  for (let at = 1; at <= calls; at++) for (const when of ['before', 'after']) await run({at, when});
  await new Promise(resolve => setImmediate(resolve));
  assert.deepEqual(unhandled.map(String), []);
});

const ticks = async worker => { await worker.idle(); for (let i = 0; i < 10; i++) await new Promise(resolve => setImmediate(resolve)); await worker.idle(); };
const hidingWrites = st => st.ops.filter(o => o.keys.some(k => k.startsWith('ch:'))).length;
const SITE_ANSWER = {on: true, selectors: ['.always-a', '#always-b', '#site-banner', '.site-wide']};

test('a write that keeps failing is tried again after 1 minute, then 10 minutes, then every hour, and never for each page; the pages that ask still get the right selectors; a new worker tries at once', async () => {
  const st = stores();
  setState(st, ON);
  st.failLocalSet.add('ch:g');
  const worker = startWorker(st, null, filesWith(HIDING));
  await ticks(worker);
  const attempts = () => st.warnings.filter(w => w.includes('could not be written')).length;
  assert.ok(!st.storage.has(INDEX_KEY), 'a failed write leaves no index');
  assert.equal(attempts(), 1);
  const asks = async count => { for (let i = 0; i < count; i++) assert.deepEqual(await message(worker, i % 2 ? {t: 'tokens', tokens: ['#cookies']} : {t: 'page'}), i % 2 ? {on: true, selectors: ['#cookies', 'div#cookies']} : SITE_ANSWER); await ticks(worker); };
  const writes = hidingWrites(st);
  await asks(50);
  assert.equal(attempts(), 1, '50 pages that ask do not start 50 writes');
  assert.equal(hidingWrites(st), writes);
  // the waits: 60 s, 600 s, 3,600 s, then 3,600 s again
  let waited = 0;
  for (const [wait, expected] of [[59_000, 1], [1_000, 2], [599_000, 2], [1_000, 3], [3_599_000, 3], [1_000, 4], [3_599_000, 4], [1_000, 5]]) {
    st.clock += wait; waited += wait;
    await asks(2);
    assert.equal(attempts(), expected, `${waited / 1000} s after the first attempt`);
  }
  st.failLocalSet.clear();
  st.clock += 3_600_000;
  await asks(2);
  assert.equal(st.storage.get(INDEX_KEY).version, VERSION, 'the retry after the disk recovered writes the index');
  const done = hidingWrites(st);
  await asks(10);
  assert.equal(hidingWrites(st), done, 'and then nothing more is written');
  // a failing worker, and a new one: it tries at once
  const st2 = stores();
  setState(st2, ON);
  st2.failLocalSet.add('ch:g');
  await ticks(startWorker(st2, null, filesWith(HIDING)));
  st2.failLocalSet.clear();
  await ticks(startWorker(st2, null, filesWith(HIDING)));
  assert.equal(st2.storage.get(INDEX_KEY).version, VERSION);
});

test('the keys of an older list that are gone are removed right after the index key, before the new keys are written', async () => {
  const st = stores();
  setState(st, ON);
  await startWorker(st, null, filesWith(HIDING)).idle();
  const next = structuredClone(HIDING);
  delete next.sites['sub.site.example'];
  next.sites['new.example'] = ['#new'];
  st.ops.length = 0;
  await startWorker(st, null, filesWith(next, 'h2-hiding', 2)).idle();
  const ops = st.ops.filter(o => o.keys.some(k => k.startsWith('ch:')));
  assert.deepEqual(ops[0], {op: 'remove', keys: [INDEX_KEY]});
  assert.deepEqual(ops[1], {op: 'remove', keys: ['ch:s:sub.site.example']});
  assert.ok(ops.slice(2, -1).every(o => o.op === 'set'));
});

test('the exceptions are 64 validated keys, all written: in a table shared lists are written once, and a domain with exceptions only has no site key', async () => {
  const hiding = structuredClone(HIDING);
  const [a, b, c, empty] = together(4);
  hiding.exceptions = {[a]: ['#x', '#y'], [b]: ['#x', '#y'], [c]: ['#z'], [empty]: []};
  const st = stores();
  setState(st, ON);
  await startWorker(st, null, filesWith(hiding)).idle();
  assert.deepEqual(st.storage.get(xKey(a)), {l: [['#x', '#y'], ['#z']], d: {[a]: 0, [b]: 0, [c]: 1}});
  for (const key of X_KEYS) if (key !== xKey(a)) assert.deepEqual(st.storage.get(key), {l: [], d: {}}, key + ' is written though it is empty');
  assert.ok(!st.storage.has('ch:s:' + a));
});

test('a damaged exceptions key is damage: the index is written again', async () => {
  for (const damage of [st => st.storage.delete(xKey('site.example')), st => st.storage.delete('ch:x:0'), st => st.storage.delete('ch:x:63'), st => st.storage.set('ch:x:7', 'junk'), st => st.storage.set('ch:x:7', {l: {}, d: {}}), st => st.storage.set('ch:x:7', {l: [], d: []}),
    st => st.storage.set('ch:g', {a: [1], h: [], n: []})]) {
    const st = stores();
    setState(st, ON);
    await startWorker(st, null, filesWith(HIDING)).idle();
    damage(st);
    await startWorker(st, null, filesWith(HIDING)).idle();
    assert.deepEqual(writtenIndex(st), {...EXPECTED_KEYS, [INDEX_KEY]: {format: 'ch3', version: VERSION, sites: 3, tokens: 3}}, String(damage));
  }
});

test('a page that found a key of its own damaged asks, and the worker that answers puts the index right; keys that are right cause no write', async () => {
  const fresh = async () => { const st = stores(); setState(st, ON); const worker = startWorker(st, null, filesWith(HIDING)); await ticks(worker); return {st, worker}; };
  let {st, worker} = await fresh();
  st.ops.length = 0;
  assert.deepEqual(await message(worker, {t: 'page'}), SITE_ANSWER);
  assert.deepEqual(await message(worker, {t: 'tokens', tokens: ['#cookies', '.consent', '.unknown']}), {on: true, selectors: ['#cookies', 'div#cookies', '.consent', 'p.consent']});
  await ticks(worker);
  assert.deepEqual(st.ops.filter(o => o.keys.some(k => k.startsWith('ch:'))), [], 'a question about keys that are right changes nothing');
  for (const [name, damage, ask] of [
    ['a site value that is not an object', st => st.storage.set('ch:s:site.example', 'junk'), {t: 'page'}],
    ['a site value with selectors that are not strings', st => st.storage.set('ch:s:site.example', {s: [1]}), {t: 'page'}],
    ['a site key that is gone', st => st.storage.delete('ch:s:site.example'), {t: 'page'}],
    ['a token value that is not an array', st => st.storage.set('ch:t:#cookies', {no: 1}), {t: 'tokens', tokens: ['#cookies']}],
    ['a token key that is gone', st => st.storage.delete('ch:t:#cookies'), {t: 'tokens', tokens: ['#cookies']}],
  ]) {
    ({st, worker} = await fresh());
    damage(st);
    const reply = await message(worker, ask);
    await ticks(worker);
    assert.deepEqual(reply, ask.t === 'page' ? SITE_ANSWER : {on: true, selectors: ['#cookies', 'div#cookies']}, name + ': the answer is the list\'s');
    assert.deepEqual(writtenIndex(st), {...EXPECTED_KEYS, [INDEX_KEY]: {format: 'ch3', version: VERSION, sites: 3, tokens: 3}}, name + ': the index is right again');
  }
});

test('hosts named like properties of an object are hosts: the worker answers for them from own keys only', async () => {
  const st = stores();
  setState(st, ON);
  const worker = startWorker(st, null, filesWith(HIDING));
  for (const host of ['constructor', '__proto__', 'toString', 'hasOwnProperty.example']) {
    assert.deepEqual(await message(worker, {t: 'page'}, `https://${host}/`), {on: true, selectors: ['.always-a', '#always-b']}, host);
  }
});

test('the worker still answers a page that asks (no index yet): the selectors of the host, then those of its tokens, minus the exceptions, and the index gets written', async () => {
  const st = stores();
  setState(st, ON);
  const worker = startWorker(st, null, filesWith(HIDING));
  assert.deepEqual(await message(worker, {t: 'page'}), {on: true, selectors: ['.always-a', '#always-b', '#site-banner', '.site-wide']});
  assert.deepEqual(await message(worker, {t: 'tokens', tokens: ['#cookies', '#onetrust', '.nothing']}), {on: true, selectors: ['#cookies', 'div#cookies']}, 'the exception of site.example removes #onetrust');
  await worker.idle();
  assert.equal(st.storage.get(INDEX_KEY).version, VERSION);
  assert.deepEqual(await message(worker, {t: 'page'}, 'https://nohide.example/'), {on: true, selectors: []});
  assert.deepEqual(await message(worker, {t: 'page'}, 'https://plain.example/'), {on: true, selectors: []});
  assert.deepEqual(await message(worker, {t: 'tokens', tokens: ['#cookies']}, 'https://plain.example/'), {on: true, selectors: []});
});

test('a page that asks while the index is missing makes a worker that woke for it write the index', async () => {
  const st = stores();
  setState(st, ON);
  await startWorker(st, null, filesWith(HIDING)).idle();
  st.storage.delete(INDEX_KEY);
  const worker = startWorker(st, null, filesWith(HIDING), false);
  await worker.idle();
  assert.equal(st.storage.get(INDEX_KEY).version, VERSION, 'the start of the worker that wakes for the page already repairs it');
  st.storage.delete(INDEX_KEY);                                              // damaged again while the worker is awake
  await message(worker, {t: 'page'});
  await worker.idle();
  assert.equal(st.storage.get(INDEX_KEY).version, VERSION, 'and so does the next question');
});

// ---- round 3: one rule for ch:x, a wait that outlives the worker, concurrent repairs, names like "__proto__"

const INDEX_SETS = st => st.ops.filter(o => o.op === 'set' && o.keys.length === 1 && o.keys[0] === INDEX_KEY).length;
const ATTEMPTS = st => st.ops.filter(o => o.op === 'remove' && o.keys.length === 1 && o.keys[0] === INDEX_KEY).length;
const RETRY_KEY = 'crescentHidingRetry';

test('the worker refuses every ch:x the page refuses, and more: the whole table is checked, the rest of the index is not touched until it is wrong', async () => {
  const damages = {
    'a list that is not an array': t => { t.l[0] = 'x'; },
    'a list with a selector that is not a string': t => { t.l[0] = [1]; },
    'a reference that is a string': t => { t.d['site.example'] = '0'; },
    'a reference that is not an integer': t => { t.d['site.example'] = 0.5; },
    'a reference below zero': t => { t.d['site.example'] = -1; },
    'a reference past the lists': t => { t.d['site.example'] = 3; },
    'a reference that is null': t => { t.d['site.example'] = null; },
    'a reference of a domain nobody reads': t => { t.d['excepted.example'] = 99; },
    'a table of d that is an array': t => { t.d = []; },
    'lists that are an object': t => { t.l = {}; },
  };
  for (const [name, damage] of Object.entries(damages)) {
    const st = stores();
    setState(st, ON);
    await startWorker(st, null, filesWith(HIDING)).idle();
    const key = xKey('site.example');
    const table = structuredClone(st.storage.get(key));
    damage(table);
    st.storage.set(key, table);
    await startWorker(st, null, filesWith(HIDING)).idle();
    assert.deepEqual(st.storage.get(key), EXPECTED_KEYS[key], name + ': rewritten');
  }
});

test('the questions of a page compare its exceptions domain by domain: a wrong list, a missing domain, an entry for a domain with none, a list of another shape are rewritten', async () => {
  const fresh = async () => { const st = stores(); setState(st, ON); const worker = startWorker(st, null, filesWith(HIDING)); await ticks(worker); return {st, worker}; };
  for (const [name, damage, host, domain = host] of [
    ['a domain points at the list of another domain', t => { t.l.push(['.x-one']); t.d['site.example'] = 1; }, 'site.example'],
    ['a domain that has exceptions has no entry', t => { delete t.d['site.example']; }, 'sub.site.example', 'site.example'],
    ['a domain with no exceptions has an entry', t => { t.l = [['.x-one']]; t.d['other.example'] = 0; }, 'other.example'],
    ['a list that has lost a selector', t => { t.l[0] = ['.x-one']; }, 'excepted.example'],
  ]) {
    const {st, worker} = await fresh();
    const key = xKey(domain);
    const table = structuredClone(st.storage.get(key));
    damage(table);
    st.storage.set(key, table);
    await message(worker, {t: 'page'}, `https://${host}/`);
    await ticks(worker);
    assert.deepEqual(st.storage.get(key), EXPECTED_KEYS[key], name);
  }
});

test('a table that the browser hands back with its keys in another order is not damage: nothing is rewritten, however many questions', async () => {
  const st = stores();
  st.sortKeys = true;
  setState(st, ON);
  const [a, b, c] = together(3).sort().reverse();
  const hiding = {...structuredClone(HIDING), exceptions: {[a]: ['#one'], [b]: ['#two'], [c]: ['#three']}};
  const worker = startWorker(st, null, filesWith(hiding));
  await ticks(worker);
  assert.deepEqual(Object.keys(st.storage.get(xKey(a)).d), [a, b, c], 'written unsorted');
  const sets = INDEX_SETS(st);
  assert.equal(sets, 1);
  for (const host of [a, b, c, 'site.example', 'sub.site.example', 'other.example']) {
    await message(worker, {t: 'page'}, `https://${host}/`);
    await message(worker, {t: 'tokens', tokens: ['#cookies', '.consent', '#onetrust']}, `https://${host}/`);
  }
  await ticks(worker);
  assert.equal(INDEX_SETS(st), sets, 'no rewrite');
  assert.deepEqual(Object.keys(sortedKeys(st.storage.get(xKey(a))).d), [c, b, a], 'the fake does hand it back sorted');
  await ticks(startWorker(st, null, filesWith(hiding)));
  assert.equal(INDEX_SETS(st), sets, 'nor does a start');
});

test('names like __proto__ and constructor are keys of the exceptions: written, kept, read back, and the fallback agrees', async () => {
  const hiding = structuredClone(HIDING);
  hiding.genericAlways = ['#p', '#c', '.keep'];
  hiding.exceptions = JSON.parse('{"__proto__": ["#p"], "constructor": ["#c"], "site.example": ["#onetrust"]}');
  const st = stores();
  setState(st, ON);
  const worker = startWorker(st, null, filesWith(hiding));
  await ticks(worker);
  const table = st.storage.get(xKey('__proto__'));
  const other = st.storage.get(xKey('constructor'));
  assert.ok(Object.prototype.hasOwnProperty.call(table.d, '__proto__'), 'an own key, not a prototype');
  assert.ok(Object.prototype.hasOwnProperty.call(other.d, 'constructor'));
  assert.deepEqual(table.l[table.d['__proto__']], ['#p']);
  assert.deepEqual(other.l[other.d.constructor], ['#c']);
  assert.equal(Object.getPrototypeOf(table.d), Object.prototype, 'the table is a plain object once stored');
  const sets = INDEX_SETS(st);
  assert.deepEqual(await message(worker, {t: 'page'}, 'https://__proto__/'), {on: true, selectors: ['#c', '.keep']});
  assert.deepEqual(await message(worker, {t: 'page'}, 'https://constructor/'), {on: true, selectors: ['#p', '.keep']});
  await ticks(worker);
  assert.equal(INDEX_SETS(st), sets, 'keys that are right are not rewritten');
  assert.ok(usableExceptionsInWorker(worker, table), 'and the worker accepts what it wrote');
});
function usableExceptionsInWorker(worker, table) { return vm.runInContext('usableExceptions', worker.context)(JSON.parse(JSON.stringify(table))); }

test('a failed write\'s wait is kept for the list version: a worker that starts again does not write before it is over, one that finds it over writes once, a new version writes at once, a browser start writes at once', async () => {
  const st = stores();
  setState(st, ON);
  st.failLocalSet.add('ch:g');
  const first = startWorker(st, null, filesWith(HIDING));
  await ticks(first);
  const t0 = st.clock;
  assert.equal(ATTEMPTS(st), 1);
  assert.deepEqual(st.session.get(RETRY_KEY), {version: VERSION, failures: 1, retryAt: t0 + 60_000});
  // a worker that was stopped, and starts again for the next page: the wait stands
  for (let i = 0; i < 5; i++) {
    const again = startWorker(st, null, filesWith(HIDING), false);
    await ticks(again);
    await message(again, {t: 'page'});
    await ticks(again);
  }
  assert.equal(ATTEMPTS(st), 1, 'five new workers and five questions before the wait is over: no write');
  // the wait is over: the next worker writes once, and the wait grows
  st.clock = t0 + 60_000;
  const over = startWorker(st, null, filesWith(HIDING), false);
  await ticks(over);
  await message(over, {t: 'page'});
  await ticks(over);
  assert.equal(ATTEMPTS(st), 2);
  assert.deepEqual(st.session.get(RETRY_KEY), {version: VERSION, failures: 2, retryAt: t0 + 60_000 + 600_000});
  // a new version of the lists: at once
  const next = startWorker(st, null, filesWith(HIDING, 'h2-hiding', 2), false);
  await ticks(next);
  assert.equal(ATTEMPTS(st), 3, 'a new list version resets the wait');
  assert.equal(st.session.get(RETRY_KEY).version, 'ch3:2:h2-hiding');
  // the browser starts again: the session storage is empty
  const started = startWorker(st, null, filesWith(HIDING), true);
  await ticks(started);
  assert.equal(ATTEMPTS(st), 4);
  // and when the write works again after the wait, the record is gone
  st.failLocalSet.clear();
  st.clock += 61_000;
  const ok = startWorker(st, null, filesWith(HIDING), false);
  await ticks(ok);
  assert.equal(st.storage.get(INDEX_KEY).version, VERSION);
  assert.equal(st.session.has(RETRY_KEY), false, 'success clears the record');
});

test('a worker keeps its own copy of the wait: it reads the record once, not for every question', async () => {
  const st = stores();
  setState(st, ON);
  st.failLocalSet.add('ch:g');
  const worker = startWorker(st, null, filesWith(HIDING));
  await ticks(worker);
  st.sessionReads = 0;
  for (let i = 0; i < 20; i++) await message(worker, {t: 'page'});
  await ticks(worker);
  assert.equal(st.sessionReads, 0, 'the copy made when the write failed is used');
  const again = startWorker(st, null, filesWith(HIDING), false);
  await ticks(again);
  st.sessionReads = 0;
  for (let i = 0; i < 20; i++) await message(again, {t: 'page'});
  await ticks(again);
  assert.equal(st.sessionReads, 0, 'and a worker that read it at its start does not read it again');
  // a healthy worker: it read the record once, at its start, and not again for any of its questions
  const healthy = stores();
  setState(healthy, ON);
  const worker2 = startWorker(healthy, null, filesWith(HIDING));
  await ticks(worker2);
  healthy.sessionReads = 0;
  for (let i = 0; i < 20; i++) await message(worker2, {t: 'page'});
  await ticks(worker2);
  assert.equal(healthy.sessionReads, 0, 'a worker that wrote the index without a failure reads no record for its questions');
});

test('a session storage that cannot be read or written does not stop the worker from writing the index, nor from keeping its wait in memory', async () => {
  const st = stores();
  setState(st, ON);
  st.sessionBroken = true;
  const worker = startWorker(st, null, filesWith(HIDING));
  await ticks(worker);
  assert.equal(st.storage.get(INDEX_KEY).version, VERSION, 'it writes');
  st.storage.delete(INDEX_KEY);
  st.failLocalSet.add('ch:g');
  await message(worker, {t: 'page'});
  await ticks(worker);
  const attempts = ATTEMPTS(st);
  for (let i = 0; i < 10; i++) await message(worker, {t: 'page'});
  await ticks(worker);
  assert.equal(ATTEMPTS(st), attempts, 'the wait is kept in memory while the record cannot be');
});

test('a forced repair asked for while the ordinary check or write is running is not lost, is not made against a half-written index, and 20 reports of the same damage give one rewrite', async () => {
  // the index is there, a key is damaged, and 20 pages report it while the worker's own start is still checking
  let st = stores();
  setState(st, ON);
  await ticks(startWorker(st, null, filesWith(HIDING)));
  st.storage.set('ch:s:site.example', 'junk');
  st.ops.length = 0; st.violations.length = 0;
  let worker = startWorker(st, null, filesWith(HIDING), false);
  const replies = await Promise.all(Array.from({length: 20}, (_, i) => message(worker, i % 2 ? {t: 'tokens', tokens: ['#cookies']} : {t: 'page'})));
  await ticks(worker);
  assert.equal(replies.length, 20);
  assert.equal(INDEX_SETS(st), 1, 'one rewrite for 20 reports');
  assert.deepEqual(st.storage.get('ch:s:site.example'), {s: ['#site-banner', '.site-wide']}, 'and it put it right');
  assert.deepEqual(st.violations, [], 'no comparison was made while the index was being written');
  // the index is missing, so the worker's own start is writing it, held half way, and pages ask meanwhile
  st = stores();
  setState(st, ON);
  let release;
  st.holdLocalSet = new Promise(resolve => { release = resolve; });
  worker = startWorker(st, null, filesWith(HIDING));
  for (let i = 0; i < 5; i++) await new Promise(resolve => setImmediate(resolve));
  const asked = Promise.all([message(worker, {t: 'page'}), message(worker, {t: 'tokens', tokens: ['#cookies']}), message(worker, {t: 'page'}, 'https://excepted.example/')]);
  for (let i = 0; i < 20; i++) await new Promise(resolve => setImmediate(resolve));
  assert.equal(st.writing, true, 'the write is in progress, held');
  assert.deepEqual(st.violations, [], 'the questions did not read the keys of their pages while it was');
  release();
  await asked;
  await ticks(worker);
  assert.equal(INDEX_SETS(st), 1, 'the pages that asked while the index was written do not cause a second write: what they read is right afterwards');
  assert.deepEqual(st.violations, []);
  assert.equal(st.storage.get(INDEX_KEY).version, VERSION);
});

test('a rewrite that cannot be made is tried once, the wait then holds for the questions after it, and nothing loops', async () => {
  const st = stores();
  setState(st, ON);
  await ticks(startWorker(st, null, filesWith(HIDING)));
  st.storage.set('ch:s:site.example', 'junk');
  st.failLocalSet.add('ch:g');
  const worker = startWorker(st, null, filesWith(HIDING), false);
  await ticks(worker);
  const attempts = ATTEMPTS(st);
  for (let i = 0; i < 10; i++) assert.deepEqual(await message(worker, {t: 'page'}), SITE_ANSWER);
  await ticks(worker);
  assert.equal(ATTEMPTS(st), attempts + 1, 'the first question tries once; the 9 after it find the wait');
});

test('a question compares the keys of its page at most twice (before and after its one rewrite), however the rewrite goes', async () => {
  const st = stores();
  setState(st, ON);
  await ticks(startWorker(st, null, filesWith(HIDING)));
  st.storage.set('ch:s:site.example', 'junk');
  st.failLocalSet.add('ch:g');
  const worker = startWorker(st, null, filesWith(HIDING), false);
  await ticks(worker);
  st.compareReads = 0;
  await message(worker, {t: 'page'});
  await ticks(worker);
  assert.ok(st.compareReads <= 2, String(st.compareReads));
});

test('a comparison that was begun before a write and answered after it is not believed: the keys it saw are the ones the write replaced', async () => {
  const st = stores();
  setState(st, ON);
  const worker = startWorker(st, null, filesWith(HIDING));
  await ticks(worker);
  st.storage.set('ch:s:site.example', 'junk');
  const sets = INDEX_SETS(st);
  let release;
  st.holdGetResult = new Promise(resolve => { release = resolve; });
  const asked = message(worker, {t: 'page'});                      // its comparison reads the damaged key and waits for the answer to arrive
  for (let i = 0; i < 20; i++) await new Promise(resolve => setImmediate(resolve));
  await vm.runInContext('ensureHidingIndex(true)', worker.context);   // meanwhile a write puts it right
  assert.equal(INDEX_SETS(st), sets + 1);
  release();
  await asked;
  await ticks(worker);
  assert.equal(INDEX_SETS(st), sets + 1, 'the stale answer caused no second write');
  assert.deepEqual(st.storage.get('ch:s:site.example'), {s: ['#site-banner', '.site-wide']});
});

const spin = async (n = 20) => { for (let i = 0; i < n; i++) await new Promise(resolve => setImmediate(resolve)); };

test('checks of the index that keep overlapping a question\'s comparison do not use up its rounds: the damage it found is rewritten once, after the check that was running', async () => {
  const st = stores();
  setState(st, ON);
  const worker = startWorker(st, null, filesWith(HIDING));
  await ticks(worker);
  st.storage.set('ch:s:site.example', 'junk');
  const sets = INDEX_SETS(st);
  let releaseCompare;
  const armCompare = () => { st.holdGetResult = new Promise(resolve => { releaseCompare = resolve; }); };
  armCompare();
  const asked = message(worker, {t: 'page'});
  for (let k = 0; k < 8; k++) {
    await spin();
    if (st.holdGetResult) break;                                     // no comparison is waiting: the question is done
    // its comparison is held; an ordinary check starts and is held; the comparison answers while that check runs, and the next comparison is held again
    let releaseCheck;
    st.holdIndexCheck = new Promise(resolve => { releaseCheck = resolve; });
    const check = vm.runInContext('ensureHidingIndex()', worker.context);
    await spin();
    const release = releaseCompare;
    armCompare();
    release();
    await spin();
    releaseCheck();
    await check;
  }
  st.holdGetResult = null;
  releaseCompare();
  await asked;
  await ticks(worker);
  assert.deepEqual(st.storage.get('ch:s:site.example'), {s: ['#site-banner', '.site-wide']}, 'the damage is put right');
  assert.equal(INDEX_SETS(st), sets + 1, 'by one rewrite');
});

test('a question whose comparison was overlapped by a write that is still running waits for that write before it compares again: it never reads half-written keys', async () => {
  const st = stores();
  setState(st, ON);
  const worker = startWorker(st, null, filesWith(HIDING));
  await ticks(worker);
  st.storage.set('ch:s:site.example', 'junk');
  const sets = INDEX_SETS(st);
  let releaseCompare, releaseWrite;
  st.holdGetResult = new Promise(resolve => { releaseCompare = resolve; });
  const asked = message(worker, {t: 'page'});
  await spin();
  assert.equal(st.holdGetResult, null, 'its comparison is waiting for its answer');
  st.holdLocalSet = new Promise(resolve => { releaseWrite = resolve; });
  const write = vm.runInContext('ensureHidingIndex(true)', worker.context);
  await spin();
  assert.equal(st.writing, true, 'a write is under way, held half way');
  st.violations.length = 0;
  releaseCompare();                                                  // the stale answer arrives while the write is still running
  await spin();
  assert.deepEqual(st.violations, [], 'the question did not compare again while the write ran');
  st.holdLocalSet = null;
  releaseWrite();
  await write;
  await asked;
  await ticks(worker);
  assert.deepEqual(st.violations, []);
  assert.equal(INDEX_SETS(st), sets + 1, 'one rewrite');
  assert.deepEqual(st.storage.get('ch:s:site.example'), {s: ['#site-banner', '.site-wide']});
});

test('a worker that cannot read the manifest leaves the wait kept for the version alone, and waits itself: the next worker still waits', async () => {
  const st = stores();
  setState(st, ON);
  st.failLocalSet.add('ch:g');
  await ticks(startWorker(st, null, filesWith(HIDING)));
  const t0 = st.clock;
  const kept = {version: VERSION, failures: 1, retryAt: t0 + 60_000};
  assert.deepEqual(st.session.get(RETRY_KEY), kept);
  // a worker that starts in the same session and cannot read the manifest
  const broken = filesWith(HIDING);
  delete broken['lists-manifest.json'];
  const blind = startWorker(st, null, broken, false);
  await ticks(blind);
  assert.deepEqual(st.session.get(RETRY_KEY), kept, 'the record of the version is not replaced');
  const fetchedBefore = blind.probe.fetched.filter(url => url.endsWith('lists-manifest.json')).length;
  for (let i = 0; i < 10; i++) await message(blind, {t: 'page'});
  await ticks(blind);
  assert.equal(blind.probe.fetched.filter(url => url.endsWith('lists-manifest.json')).length, fetchedBefore, 'and that worker waits too: no question reads the manifest again');
  // the next worker can read it, and the wait for the version still holds
  st.clock = t0 + 30_000;
  const attempts = ATTEMPTS(st);
  const next = startWorker(st, null, filesWith(HIDING), false);
  await ticks(next);
  await message(next, {t: 'page'});
  await ticks(next);
  assert.equal(ATTEMPTS(st), attempts, 'no write before the kept wait is over');
});

test('a forced rewrite that fails before it touches the index makes the wait grow: a check that finds the index in place does not clear the count; a write that works does', async () => {
  const st = stores();
  setState(st, ON);
  const worker = startWorker(st, null, filesWith(HIDING));
  await ticks(worker);
  st.storage.set('ch:s:site.example', 'junk');
  st.failLocalRemove.add(INDEX_KEY);
  const t0 = st.clock;
  await message(worker, {t: 'page'});
  await ticks(worker);
  assert.deepEqual(st.session.get(RETRY_KEY), {version: VERSION, failures: 1, retryAt: t0 + 60_000});
  assert.equal(st.storage.get(INDEX_KEY).version, VERSION, 'the index is still in place');
  st.clock = t0 + 60_000;
  await message(worker, {t: 'page'});
  await ticks(worker);
  assert.deepEqual(st.session.get(RETRY_KEY), {version: VERSION, failures: 2, retryAt: t0 + 60_000 + 600_000}, 'the second failure waits 10 minutes');
  st.failLocalRemove.clear();
  st.clock = t0 + 60_000 + 600_000;
  await message(worker, {t: 'page'});
  await ticks(worker);
  assert.deepEqual(st.storage.get('ch:s:site.example'), {s: ['#site-banner', '.site-wide']});
  assert.equal(st.session.has(RETRY_KEY), false, 'the write that worked clears the record');
});

test('a ch:x that is damaged when the keys of a page are compared is rewritten, not trusted and not a crash', async () => {
  const st = stores();
  setState(st, ON);
  const worker = startWorker(st, null, filesWith(HIDING));
  await ticks(worker);
  const sets = INDEX_SETS(st);
  st.garbleTableInComparison = true;
  await message(worker, {t: 'page'});
  await ticks(worker);
  assert.equal(INDEX_SETS(st), sets + 1, 'one rewrite');
});
