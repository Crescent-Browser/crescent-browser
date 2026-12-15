// Copyright 2026 Crescent Authors. MIT License.
// Crescent Blocking: the built-in extension's service worker (docs/implementation-status.md, "Blocking ads, trackers and cookie banners").
//
// It does two things and talks to nothing outside the browser:
//
//  1. It keeps the extension's dynamic declarativeNetRequest rules equal to what the browser says is wanted. The browser writes
//     {v, adsAndTrackers, cookieBanners, sitesOff} under STATE_KEY in chrome.storage.local (the truth is in the browser's preferences, never in this
//     extension's own enabled state). The rules are the converted lists, merged (tools/filter_lists_dnr.py): ads and trackers are two ranges of ids
//     turned on and off together, cookie banners a third; a site turned off is one allowAllRequests rule for that page. They are dynamic rules because
//     Chromium does not index the static rulesets of a component extension.
//  2. It answers the content script (content_script.js): which element-hiding selectors apply to the page's host. It keeps nothing of the question.
//
// The installed rules are the truth. Every pass reads them back (getDynamicRules) and compares them with what the switches and the list of sites require; the record
// of what this worker installed (APPLIED_KEY) is only a shortcut that says "these ids, this many, this fingerprint", and is trusted only while the installed rules
// still match it. A write that was interrupted after the rules changed and before the record did (a browser quit, a worker stopped mid-pass) is therefore repaired on
// the next start, switch change or install, never believed. (A worker that was stopped for being idle and wakes for a page's question has nothing to repair that a start
// or a change would not have found: it reads the rules back once for each browser session, because reading 15,000 rules takes about a second.)
//
// A change of the list of sites alone (the shield, the command) is applied at once, without reading the other 15,000 rules back: one updateDynamicRules call that replaces the
// per-site rules. When a pass is done, whichever kind, the worker writes ACK_KEY: the session and sequence number of the state it applied (the browser writes both into STATE_KEY
// with every change). The browser reloads a page after turning blocking back on for its site only when that acknowledgment names its change, so a reload never meets the
// exception that is still installed.
//
// Nothing here is sent anywhere; no rule, host or answer is logged or stored beyond STATE_KEY, APPLIED_KEY, REPORT_KEY and ACK_KEY on this computer.
'use strict';

const STATE_KEY = 'crescentBlocking';          // written by the browser
const APPLIED_KEY = 'crescentBlockingApplied'; // what these rules are, written here
const REPORT_KEY = 'crescentBlockingReport';   // how the last install went (counts only)
const ACK_KEY = 'crescentBlockingAck';         // {session, seq} of the state the last finished pass applied: what the browser waits for before it reloads a page
const RECORD_FORMAT = 'r2';                    // the record's format: a record of another format is not believed (r2: the fingerprint covers each rule's action and condition)
const VERIFIED_KEY = 'crescentBlockingVerified'; // in storage.session (gone when the browser quits): the rules were read back and found right, or put right, this browser session
const IDS = {ads: 1, trackers: 100001, 'cookie-banners': 200001};
const GROUP_SPAN = 100000;                     // each list owns the ids IDS[name] .. IDS[name] + GROUP_SPAN - 1 (the converter's ranges)
const SITE_ID_BASE = 900001;
const SITE_SPAN = 1000;                        // the per-site rules own SITE_ID_BASE .. SITE_ID_BASE + SITE_SPAN - 1; every other dynamic id is not ours to keep
const SITE_PRIORITY = 10;                      // above every rule of the lists (1 to 4)
const MAX_SITES = 500;                         // the same cap the browser keeps; one regular expression each, and 1,000 are allowed in all
const HOST = /^[a-z0-9_-]+(\.[a-z0-9_-]+)*$/;

const dnr = chrome.declarativeNetRequest;

function normalizeState(raw) {
  const state = raw && typeof raw === 'object' ? raw : {};
  const sites = Array.isArray(state.sitesOff) ? state.sitesOff.filter(h => typeof h === 'string' && HOST.test(h)) : [];
  return {
    adsAndTrackers: state.adsAndTrackers !== false,
    cookieBanners: state.cookieBanners !== false,
    sitesOff: [...new Set(sites)].sort().slice(0, MAX_SITES),
    session: typeof state.session === 'string' && /^[a-z0-9]{1,64}$/.test(state.session) ? state.session : '',   // which browser run wrote it, and the number of the write
    seq: Number.isSafeInteger(state.seq) && state.seq >= 0 ? state.seq : 0,
  };
}

async function readState() {
  const stored = await chrome.storage.local.get(STATE_KEY);
  return normalizeState(stored[STATE_KEY]);
}

// The key of a page: the exact host, lowercase, without a leading "www." (the rule of the per-site list).
function siteKey(host) {
  host = String(host || '').toLowerCase();
  return host.startsWith('www.') ? host.slice(4) : host;
}

async function readJson(name) {
  const response = await fetch(chrome.runtime.getURL(name));
  return response.json();
}

// ------------------------------------------------------------------------------------------------------------------------------ network rules

function siteRule(host, index) {
  const escaped = host.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
  return {
    id: SITE_ID_BASE + index, priority: SITE_PRIORITY, action: {type: 'allowAllRequests'},
    condition: {regexFilter: '^https?://(www\\.)?' + escaped + '(:[0-9]+)?([/?#]|$)', resourceTypes: ['main_frame']},
  };
}

const regexChecked = new Map();
async function regexIsSupported(rule) {
  const c = rule.condition;
  if (!c.regexFilter) return true;
  const key = (c.isUrlFilterCaseSensitive ? 'c:' : 'i:') + c.regexFilter;
  if (!regexChecked.has(key)) {
    const result = await dnr.isRegexSupported({regex: c.regexFilter, isCaseSensitive: !!c.isUrlFilterCaseSensitive});
    regexChecked.set(key, !!result.isSupported);
  }
  return regexChecked.get(key);
}

async function usable(rules, report) {
  const kept = [];
  for (const rule of rules) {
    if (await regexIsSupported(rule)) kept.push(rule);
    else report.regexLeftOut += 1;
  }
  return kept;
}

// updateDynamicRules refuses the whole call for one bad rule; a list must never fall back to no list, so the rule it names is left out and the call repeated.
// Returns the ids of the rules it left out.
async function updateRules(remove, add) {
  const refused = [];
  for (let attempt = 0; attempt < 50; attempt++) {
    try {
      await dnr.updateDynamicRules({removeRuleIds: remove, addRules: add});
      return refused;
    } catch (error) {
      const named = /rule with id (\d+)/i.exec(String(error && error.message));
      const index = named ? add.findIndex(rule => rule.id === Number(named[1])) : -1;
      if (index < 0) throw error;
      refused.push(add[index].id);
      add.splice(index, 1);
    }
  }
  throw new Error('too many rules refused');
}

// Which of our ranges an id is in: a list's name, 'sites', or null (not ours: it is removed).
function groupOf(id) {
  for (const [name, base] of Object.entries(IDS)) if (id >= base && id < base + GROUP_SPAN) return name;
  return id >= SITE_ID_BASE && id < SITE_ID_BASE + SITE_SPAN ? 'sites' : null;
}

// A value written the same way whatever the order of its keys (arrays keep theirs).
function canonical(value) {
  if (Array.isArray(value)) return '[' + value.map(canonical).join(',') + ']';
  if (value && typeof value === 'object') return '{' + Object.keys(value).sort().map(key => JSON.stringify(key) + ':' + canonical(value[key])).join(',') + '}';
  return JSON.stringify(value);
}

function hash32(text, seed) {                    // FNV-1a
  let h = seed >>> 0;
  for (let i = 0; i < text.length; i++) { h ^= text.charCodeAt(i); h = Math.imul(h, 16777619) >>> 0; }
  return h;
}

// What a set of rules is, in a few numbers: how many, the sum of their ids, and two hashes over each rule's id, priority, action and condition. A list with one rule missing,
// replaced, or changed under the same id (a block that became an allow, a domain that left a list) does not have the fingerprint it had.
function fingerprint(rules) {
  let count = 0;
  let sum = 0;
  let added = 0;
  let mixed = 0;
  for (const rule of rules) {
    const text = rule.id + '|' + rule.priority + '|' + canonical(rule.action || {}) + '|' + canonical(rule.condition || {});
    count += 1;
    sum += rule.id;
    added = (added + hash32(text, 2166136261)) >>> 0;
    mixed = (mixed ^ hash32(text, 0x9747b28c)) >>> 0;
  }
  return count + ':' + sum + ':' + added + ':' + mixed;
}

function ruleIdentity(rule) {
  const c = rule.condition || {};
  return [rule.id, rule.priority, rule.action && rule.action.type, c.regexFilter, c.isUrlFilterCaseSensitive ? 'c' : 'i', (c.resourceTypes || []).join(',')].join('|');
}

function wantedGroups(state) {
  return {ads: state.adsAndTrackers, trackers: state.adsAndTrackers, 'cookie-banners': state.cookieBanners};
}

// What the worker says when something it relies on fails: a short line, never a rule, host or address.
function log(what, error) {
  console.warn('Crescent Blocking: ' + what + (error ? ': ' + String(error && error.message || error).slice(0, 100) : ''));
}

// "A pass has vouched for the rules in this browser session" is a flag in storage.session (gone when the browser quits). It is cleared BEFORE anything is changed, by the full pass
// and by the sites-only one, and set again only when the record and the acknowledgment are written, so a pass that is stopped in between leaves it cleared. If it cannot be
// cleared (the storage failing) that is recorded as well as it can be, in the report's `unverified` mark (which every check of the flag reads) and in this worker's memory, so that
// a flag left standing from an earlier pass is not believed next to it.
let unvouchedHere = false;

async function isVouched() {
  if (unvouchedHere) return false;
  const flag = (await chrome.storage.session.get(VERIFIED_KEY))[VERIFIED_KEY] === true;
  const report = (await chrome.storage.local.get(REPORT_KEY))[REPORT_KEY];
  return flag && !(report && report.unverified === true);
}

// Puts "this pass cannot be believed" on record in the report (every check of the flag reads it), merging into what the report holds if that can be read and standing alone if it
// cannot. `extra` is added (an error, say). Returns whether the mark was written.
async function markUnverified(extra) {
  let current = {};
  try {
    const found = (await chrome.storage.local.get(REPORT_KEY))[REPORT_KEY];
    if (found && typeof found === 'object') current = found;
  } catch (error) {
    log('the report could not be read to mark the pass unverified', error);
  }
  try {
    await chrome.storage.local.set({[REPORT_KEY]: {...current, ...extra, unverified: true}});
    return true;
  } catch (error) {
    log('the pass could not be marked as unverified', error);
    return false;
  }
}

// Returns true if the flag is on record as cleared, false if it could not be (and is marked as unverified instead, in this worker's memory and in the report).
async function unvouch() {
  try {
    await chrome.storage.session.set({[VERIFIED_KEY]: false});
    return true;
  } catch (error) {
    try {
      await chrome.storage.session.remove(VERIFIED_KEY);
      return true;
    } catch (second) {
      log('the verification flag could not be cleared', second);
      unvouchedHere = true;
      await markUnverified({});
      return false;
    }
  }
}

// After the record and the acknowledgment are written: a pass that cleared the flag says it ran to its end.
async function revouch(cleared) {
  if (!cleared) return;
  try {
    await chrome.storage.session.set({[VERIFIED_KEY]: true});
    unvouchedHere = false;
  } catch (error) {
    log('the verification flag could not be set', error);
  }
}

async function readApplied() {
  const applied = (await chrome.storage.local.get(APPLIED_KEY))[APPLIED_KEY];
  return applied && typeof applied === 'object' ? applied : {};
}

// Does what the last pass that ran to its end applied differ from what the browser says now? (Storage only: no rule is read.) A worker stopped before it began a pass for a
// change leaves exactly this.
async function changedSinceLastPass() {
  const state = await readState();
  const applied = await readApplied();
  const groups = applied.groups && typeof applied.groups === 'object' ? applied.groups : {};
  const wanted = wantedGroups(state);
  for (const name of Object.keys(wanted)) if (Boolean(groups[name] && groups[name].on) !== wanted[name]) return true;
  return JSON.stringify(applied.sites || []) !== JSON.stringify(state.sitesOff);
}

// The version of the lists (and of the record's format) the record is for.
async function listsVersion() {
  const manifest = await readJson('lists-manifest.json');
  const files = new Map(manifest.lists.filter(entry => entry.file.startsWith('rules-')).map(entry => [entry.name, entry]));
  return {manifest, files, version: RECORD_FORMAT + ':' + manifest.format + ':' + manifest.sequence + ':' + [...files.values()].map(entry => entry.sha256).sort().join(',')};
}

// How an install went, as counts. A pass that changed nothing keeps what an earlier pass counted: it never says "no rule was left out" because it left none out this time.
function totalsOf(groups, siteLeftOut, siteErrors, repaired) {
  const totals = {regexLeftOut: siteLeftOut, ruleErrors: siteErrors, repaired};
  for (const name of Object.keys(groups)) {
    totals.regexLeftOut += groups[name].leftOut || 0;
    totals.ruleErrors += groups[name].errors || 0;
  }
  return totals;
}

// Writes what changed among the record, the counts and the acknowledgment. The counts are rewritten whenever they differ from what is stored, an earlier error included: a
// pass that ran to its end does not leave "the read failed" standing.
async function finish(state, record, totals, force) {
  const out = {};
  if (force) out[APPLIED_KEY] = record;
  const current = (await chrome.storage.local.get(REPORT_KEY))[REPORT_KEY];
  if (JSON.stringify(current) !== JSON.stringify(totals)) out[REPORT_KEY] = totals;
  if (Object.keys(out).length) await chrome.storage.local.set(out);
  // The acknowledgment, last: the rules are changed and the record says so.
  await chrome.storage.local.set({[ACK_KEY]: {session: state.session, seq: state.seq}});
}

// A change of the list of sites alone, applied at once: the per-site rules are replaced by one updateDynamicRules call, and nothing else is read or changed. Only when the lists
// are the ones the record is for, the switches are what the record applied, and a pass has run to its end in this browser session (it vouches for the rest of the rules). Returns
// false when it does not apply, and the caller runs a full pass.
async function applySitesOnly() {
  const state = await readState();
  const {version} = await listsVersion();
  const applied = await readApplied();
  const groups = applied.groups && typeof applied.groups === 'object' ? applied.groups : {};
  if (applied.version !== version) return false;
  const wanted = wantedGroups(state);
  for (const name of Object.keys(wanted)) if (Boolean(groups[name] && groups[name].on) !== wanted[name]) return false;
  if (!(await isVouched())) return false;
  if (JSON.stringify(applied.sites || []) === JSON.stringify(state.sitesOff)) {
    // the same sites as the pass that vouches for the rules applied (a write of a new number, nothing else): nothing to change, and the browser is told so
    await finish(state, {...applied, version}, (await chrome.storage.local.get(REPORT_KEY))[REPORT_KEY] || totalsOf(groups, 0, 0, 0), false);
    return true;
  }
  const report = {regexLeftOut: 0};
  const sites = await usable(state.sitesOff.map(siteRule), report);
  // every id of the per-site range is removed (an id that is not installed is ignored): the block is replaced whole, whatever the record says it held
  const remove = [];
  for (let i = 0; i < SITE_SPAN; i++) remove.push(SITE_ID_BASE + i);
  const cleared = await unvouch();                    // before the rules change: a pass stopped from here on does not leave the word of an earlier one standing
  const refused = await updateRules(remove, sites);
  const record = {...applied, version, sites: state.sitesOff};
  const totals = totalsOf(groups, report.regexLeftOut, refused.length, 0);
  if (!cleared) totals.unverified = true;
  await finish(state, record, totals, true);
  await revouch(cleared);
  return true;
}

async function reconcile() {
  // A pass that is stopped must not leave the word of an earlier pass standing: the next worker that wakes reads the rules back. If that cannot be put on record as cleared,
  // this pass does not vouch for anything either.
  const vouches = await unvouch();
  const state = await readState();
  const {files, version} = await listsVersion();
  const applied = await readApplied();
  // The record is used only for this version of the lists, and only as a shortcut (see the top of the file).
  const record = applied.version === version && applied.groups && typeof applied.groups === 'object' ? applied.groups : {};
  const wanted = wantedGroups(state);

  // What is installed now, by range. An id outside every range is not ours to keep.
  const installed = new Map();
  const remove = [];
  for (const rule of await dnr.getDynamicRules()) {
    const group = groupOf(rule.id);
    if (!group) { remove.push(rule.id); continue; }
    if (!installed.has(group)) installed.set(group, []);
    installed.get(group).push(rule);
  }

  const add = [];
  const added = new Map();                       // group -> {leftOut} for the groups installed in this pass
  const next = {};                               // the record to write
  let repaired = 0;
  for (const [name, entry] of files) {
    const have = installed.get(name) || [];
    const ids = have.map(rule => rule.id);
    const kept = record[name];
    if (!wanted[name]) {
      if (ids.length) {
        remove.push(...ids);
        // a list that was in place as the record says is an ordinary switch-off; rules the record does not account for are a repair
        if (!(kept && kept.on && kept.fingerprint === fingerprint(have))) repaired += 1;
      }
      next[name] = {on: false};
      continue;
    }
    if (kept && kept.on && kept.fingerprint === fingerprint(have)) {
      next[name] = kept;                         // in place, exactly as installed before
      continue;
    }
    // not there, only partly there, or not what the record says (a new profile, new lists, an interrupted pass): the whole list goes back
    if (kept && kept.on) repaired += 1;
    remove.push(...ids);
    const report = {regexLeftOut: 0};
    add.push(...await usable(await readJson(entry.file), report));
    added.set(name, report);
  }

  // The per-site rules: replaced as a set when they are not what the list says (at most 500 of them).
  const sites = await usable(state.sitesOff.map(siteRule), {regexLeftOut: 0});
  const haveSites = installed.get('sites') || [];
  const sitesInPlace = JSON.stringify(haveSites.map(ruleIdentity).sort()) === JSON.stringify(sites.map(ruleIdentity).sort());
  const siteLeftOut = state.sitesOff.length - sites.length;
  if (!sitesInPlace) {
    remove.push(...haveSites.map(rule => rule.id));
    add.push(...sites);
  }

  const call = Boolean(remove.length || add.length);
  const refused = call ? await updateRules([...new Set(remove)], add) : [];
  const refusedBy = {};
  for (const id of refused) refusedBy[groupOf(id)] = (refusedBy[groupOf(id)] || 0) + 1;
  for (const [name, report] of added) {
    const rules = add.filter(rule => groupOf(rule.id) === name);
    next[name] = {on: true, fingerprint: fingerprint(rules), leftOut: report.regexLeftOut, errors: refusedBy[name] || 0};
  }
  const totals = totalsOf(next, siteLeftOut, refusedBy.sites || 0, repaired);
  if (!vouches) totals.unverified = true;
  // The record is what the installed rules are, written every time: a pass that finds the rules it wants already installed (it recovers a stopped one) still rewrites the record
  // from them, because the record it found may be the stopped pass's stale one (its list of sites says nothing of an exception that is installed), and it is about to vouch.
  await finish(state, {version, groups: next, sites: state.sitesOff}, totals, true);
  // Only a pass that ran to its end, and could say it began, says so: one that was stopped is run again by the next worker that starts.
  await revouch(vouches);
}

// One pass at a time, and one more after it if the state changed meanwhile. `mode`: 'full' (an install or update of the lists), 'verify' (a start or a wake: a pass that is
// already running is enough), 'change' (the browser wrote a new state: a change of the sites alone is applied at once, anything else is a full pass).
let running = null;
let again = false;
let againFull = false;
function reconcileSoon(mode = 'full') {
  if (running) {
    if (mode !== 'verify') {
      again = true;
      againFull = againFull || mode === 'full';
    }
    return running;
  }
  running = (async () => {
    let wantFull = mode !== 'change';
    for (;;) {
      again = false;
      try {
        let done = false;
        if (!wantFull) done = await applySitesOnly().catch(error => { log('a change of the sites could not be applied alone', error); return false; });
        if (!done) await reconcile();
      } catch (error) {
        // A pass that failed vouches for nothing, whatever flag an earlier pass left standing: this worker remembers it, and the report says "unverified" next to the error (merged
        // into what it holds, or alone if that cannot be read), so that a restarted worker does not believe the flag. (The flag itself was cleared, or marked, as the pass began.)
        // Saying so can fail too (the worker is being stopped): that must not become a second, unhandled error.
        unvouchedHere = true;
        await markUnverified({error: String(error && error.message || error).slice(0, 200)}).catch(() => false);
      }
      if (!again) break;
      wantFull = againFull;
      againFull = false;
    }
  })().finally(() => { running = null; });
  return running;
}

// ------------------------------------------------------------------------------------------------------------------------------ element hiding

let hidingData = null;
function hiding() {
  if (!hidingData) hidingData = readJson('hiding-cookie-banners.json');
  return hidingData;
}

function domainChain(host) {
  const parts = host.split('.');
  const chain = [];
  for (let i = 0; i < parts.length; i++) chain.push(parts.slice(i).join('.'));
  return chain;
}

// The selectors that apply to a host, and, when `tokens` (ids as "#id", classes as ".class" the page has) are given, the ones that go with those tokens.
async function selectorsFor(host, tokens) {
  const state = await readState();
  if (!state.cookieBanners || state.sitesOff.includes(siteKey(host))) return {on: false, selectors: []};
  const data = await hiding();
  const chain = domainChain(String(host).toLowerCase());
  if (chain.some(domain => data.noHiding.includes(domain))) return {on: true, selectors: []};
  const excluded = new Set();
  for (const domain of chain) for (const selector of data.exceptions[domain] || []) excluded.add(selector);
  const generic = !chain.some(domain => data.noGeneric.includes(domain));
  const found = [];
  if (!tokens) {
    if (generic) found.push(...data.genericAlways);
    for (const domain of chain) found.push(...(data.sites[domain] || []));
  } else if (generic) {
    for (const token of tokens) found.push(...(data.genericByToken[token] || []));
  }
  return {on: true, selectors: [...new Set(found)].filter(selector => !excluded.has(selector))};
}

chrome.runtime.onMessage.addListener((message, sender, respond) => {
  if (!message || sender.id !== chrome.runtime.id || !sender.tab || sender.frameId !== 0) return false;
  const url = new URL(sender.url || sender.tab.url || 'about:blank');
  if (url.protocol !== 'http:' && url.protocol !== 'https:') return false;
  const host = url.hostname;
  if (message.t === 'page') {
    selectorsFor(host, null).then(respond, () => respond({on: false, selectors: []}));
    return true;
  }
  if (message.t === 'tokens' && Array.isArray(message.tokens)) {
    const tokens = message.tokens.filter(t => typeof t === 'string' && t.length < 120).slice(0, 5000);
    selectorsFor(host, tokens).then(respond, () => respond({on: false, selectors: []}));
    return true;
  }
  return false;
});

// ----------------------------------------------------------------------------------------------------------------------------------- events

// Read the rules back once for each browser session: the first worker of the session does (at a browser start, or for a page's question), later wakes do not. The session
// storage is emptied when the browser quits, so a start always has its pass. An install or update of the lists always has one, and so does every change of the switches or sites.
// A wake in the same session still has a pass if the last pass did not run to its end (it cleared the flag when it began) or the switches or sites are not what it applied.
function verifyOnce() {
  Promise.all([isVouched(), changedSinceLastPass()]).then(([vouched, changed]) => {
    if (!vouched || changed) reconcileSoon('verify');
  }, () => reconcileSoon('verify'));
}
chrome.runtime.onInstalled.addListener(() => { reconcileSoon('full'); });
chrome.runtime.onStartup.addListener(() => { verifyOnce(); });
chrome.storage.onChanged.addListener((changes, area) => {
  if (area === 'local' && changes[STATE_KEY]) reconcileSoon('change');
});
// A service worker that starts for any other reason (a page's message after it was stopped for being idle) checks that the rules are the wanted ones only if no pass has run
// to its end in this browser session; the session storage is emptied when the browser quits, so every browser start has its pass.
verifyOnce();
