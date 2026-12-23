// Copyright 2026 Crescent Authors. MIT License.
// The rules of the cookie-banner content script (chromium/crescent/content_blocking/extension/content_script.js), run against a small stand-in for a page: D3 of
// docs/plans/content-blocking-desktop.md. It hides what it is told to hide and never answers a banner; it undoes a scroll lock only for a banner it has just seen
// hidden by its own rule (the lock present in that same look), once for each banner, and only on `html` or `body` that are locked; it does nothing while blocking is
// off for the page; it works in the main frame only; it asks the service worker for nothing but the page's address and the ids and classes the page has; and after
// the first look it reads only what the page changed.
//
// Where the selectors come from (D3 and the "hiding index" of service_worker.js): a page reads them from chrome.storage.local, from the keyed copy of the list the worker
// writes, and does not message the worker; only a page that finds no usable index asks it, once. The tests below that need the index get it by running the real service worker
// (its install writes the index), and compare what the page hides with what the worker's own `selectorsFor` answers for the same host and tokens, on a small fixture and on the
// real hiding-cookie-banners.json.
//
// The stand-in is a model, not a browser. It has elements with ids, classes and children, a table of which selector matches which element, computed styles that
// follow our style sheet (an element our selector matches reads `display: none` and carries the marker, wherever and whenever it is added), a clock the tests move,
// and a MutationObserver that delivers the records a test gives it (`p.mutate`). What it cannot say is whether Chromium's selector engine, style system or
// MutationObserver behave so: tools/chromium-content-blocking-smoke.mjs checks the banner and the scroll lock in the browser, on a fixture page.
import assert from 'node:assert/strict';
import {readFileSync} from 'node:fs';
import {resolve} from 'node:path';
import test from 'node:test';
import vm from 'node:vm';
import {fileURLToPath} from 'node:url';

const root = resolve(fileURLToPath(import.meta.url), '../..');
export const SCRIPT_PATH = process.env.CRESCENT_CONTENT_SCRIPT || resolve(root, 'chromium/crescent/content_blocking/extension/content_script.js');
const SOURCE = readFileSync(SCRIPT_PATH, 'utf8');

const LOCK = {overflow: 'hidden', overflowY: 'hidden', position: 'fixed', top: '-300px'};
const TOKEN_QUERY = '[id],[class]';

// `matches`: selector -> the names of the elements it matches (one name or a list).
// `store`: what chrome.storage.local holds, a Map, or a function of the number of the read (0, 1, ...) that returns the Map that read sees (a page that reads while the worker
// writes). Nothing by default: no index, so the page asks the worker. `onMessage(message)`: the worker's answer (a value or a promise), instead of the defaults.
function page({selectorsFor = () => ({on: true, selectors: []}), tokenSelectors = {}, markHidden = true, markOnly = false, protocol = 'https:', top = true, elements = [], bodyStyle = {},
  htmlStyle = {}, matches = {}, invalid = [], hostname = 'fixture.example', store = new Map(), readFails = false, noStorage = false, onMessage = null} = {}) {
  const log = {messages: [], reads: [], styles: [], scrolls: [], inline: [], attributesSet: [], scans: {document: 0, selectors: 0}};
  const clock = {now: 1_000_000};
  const timers = [];
  const observed = {callback: null, options: null, disconnected: false};
  const names = value => [].concat(value || []);
  const inserted = new Set();          // the selectors of our style sheets
  const check = list => { if (list.split(',').some(selector => invalid.includes(selector))) throw new Error('not a selector'); };   // one bad selector fails the whole query

  const make = (def, parent = null) => {
    const {name, id = '', classes = [], computed = {}, children = []} = def;
    const el = {name, id, classList: classes, nodeType: 1, parent, children: [], isConnected: true,
      computed: {display: 'block', overflow: 'visible', overflowY: 'visible', position: 'static', top: 'auto', ...computed}, style: {top: ''}};
    el.style.setProperty = (key, value, priority) => { log.inline.push({element: name, key, value, priority}); el.computed[key] = value; if (key === 'overflow') el.computed.overflowY = value; };
    el.setAttribute = (k, v) => log.attributesSet.push({element: name, k, v});
    el.getAttribute = () => '';
    el.hit = list => { check(list); return list.split(',').some(selector => names(matches[selector]).includes(name)); };
    el.matches = list => el.isConnected && el.hit(list);
    el.descendants = () => el.children.flatMap(child => [child, ...child.descendants()]);
    el.querySelectorAll = list => (list === TOKEN_QUERY ? el.descendants().filter(e => e.id || e.classList.length) : el.descendants().filter(e => e.isConnected && e.hit(list)));
    for (const child of children) el.children.push(make(child, el));
    return el;
  };
  const html = make({name: 'html', computed: {overflow: 'visible', ...htmlStyle}});
  const body = make({name: 'body', computed: {...bodyStyle}});
  const top_level = elements.map(def => make(def, html));
  html.children.push(body, ...top_level);
  const all = () => html.descendants().concat(html);

  const ours = el => el.isConnected && [...inserted].some(selector => names(matches[selector]).includes(el.name));
  const document = {
    readyState: 'complete', documentElement: html, body,
    createElement: tag => ({tag, textContent: '', attrs: {}, setAttribute(k, v) { this.attrs[k] = v; }}),
    createDocumentFragment: () => ({querySelector: selector => { if (invalid.includes(selector)) throw new Error('not a selector'); return null; }}),
    querySelectorAll: list => {
      if (list === TOKEN_QUERY) { log.scans.document += 1; return all().filter(e => e.isConnected && (e.id || e.classList.length)); }
      log.scans.selectors += 1;
      return all().filter(e => e.isConnected && e !== html && e.hit(list));
    },
    querySelector: list => { log.scans.selectors += 1; return all().find(e => e.isConnected && e !== html && e.hit(list)) || null; },
    addEventListener: () => {},
  };
  html.appendChild = node => {              // our style sheet: every rule is "display none" and our marker
    log.styles.push(node);
    for (const rule of node.textContent.split('\n')) {
      const m = /^(.*)\{display:none !important;--crescent-hid:1\}$/.exec(rule);
      if (m) inserted.add(m[1]);
    }
  };
  const chrome = {runtime: {lastError: undefined, sendMessage: (message, callback) => {
    log.messages.push(message);
    const answer = onMessage ? onMessage(message) : message.t === 'page' ? selectorsFor(message) : {on: true, selectors: message.tokens.flatMap(t => tokenSelectors[t] || [])};
    Promise.resolve(answer).then(callback);
  }}};
  if (!noStorage) {
    chrome.storage = {local: {get: keys => {
      const names = [].concat(keys);
      const number = log.reads.length;
      log.reads.push(names);
      if (readFails) return Promise.reject(new Error('the read failed'));
      const map = typeof store === 'function' ? store(number) : store;
      const out = {};
      for (const name of names) if (map.has(name)) out[name] = structuredClone(map.get(name));
      return Promise.resolve(out);
    }}};
  }
  const window = {scrollTo: (x, y) => log.scrolls.push([x, y])};
  window.top = top ? window : {};
  const context = {
    window, document, chrome, location: {protocol, hostname},
    getComputedStyle: el => {
      const hidden = ours(el) && markHidden;
      return {display: hidden && !markOnly ? 'none' : el.computed.display, overflow: el.computed.overflow, overflowY: el.computed.overflowY, position: el.computed.position,
        top: el.computed.top, getPropertyValue: key => (key === '--crescent-hid' && ours(el) && (markHidden || markOnly) ? '1' : '')};
    },
    // delivers what `p.mutate` gives it, like the browser's would, until the script disconnects it
    MutationObserver: class {
      constructor(callback) { observed.callback = callback; }
      observe(target, options) { observed.options = options; observed.disconnected = false; }
      disconnect() { observed.disconnected = true; }
    },
    setTimeout: (fn, ms) => { timers.push({fn, due: clock.now + ms}); return timers.length; },
    Date: {now: () => clock.now}, queueMicrotask, Promise, Set, Map, WeakSet, Array, Number, parseFloat, JSON,
  };
  vm.createContext(context);
  vm.runInContext(SOURCE, context, {filename: 'content_script.js'});
  const settle = async () => { for (let i = 0; i < 10; i++) await new Promise(r => setImmediate(r)); };
  // the selectors of every rule of our style sheets, in the order they were inserted
  const hiddenSelectors = () => log.styles.flatMap(node => node.textContent.split('\n').map(rule => /^(.*)\{display:none !important;--crescent-hid:1\}$/.exec(rule)?.[1]).filter(x => x !== undefined));
  return {
    log, body, html, observed, settle, hiddenSelectors,
    el: name => all().find(e => e.name === name),
    // a new element in the page (under body), with its own matches table entry if the test gave one
    add: def => { const el = make(def, body); body.children.push(el); return el; },
    // a selector now matches this element (its class changed, say): the table the stand-in's selector engine reads
    setMatch: (selector, name) => { matches[selector] = name; },
    remove: name => { const el = all().find(e => e.name === name); el.isConnected = false; for (const d of el.descendants()) d.isConnected = false; },
    lock: (target, style) => { Object.assign(target.computed, style); },
    // the records the browser would give the observer for these changes
    mutate: ({added = [], changed = []}) => {
      if (observed.disconnected || !observed.callback) return;
      observed.callback([...added.map(node => ({type: 'childList', addedNodes: [node]})), ...changed.map(target => ({type: 'attributes', target}))]);
    },
    // move the clock and run the timers that fall due
    advance: async ms => {
      clock.now += ms;
      for (const t of timers.splice(0).filter(t => t.due <= clock.now).sort((a, b) => a.due - b.due)) { t.fn(); await settle(); }
    },
  };
}

const bannerPage = (extra = {}) => page({selectorsFor: () => ({on: true, selectors: ['#banner']}), matches: {'#banner': 'banner'}, elements: [{name: 'banner', id: 'banner'}], ...extra});
const bodyInline = p => p.log.inline.filter(i => i.element === 'body').map(i => [i.key, i.value, i.priority]);

test('a locked page under a banner we hid is unlocked: overflow auto and position static, as inline !important', async () => {
  const p = bannerPage({bodyStyle: LOCK});
  await p.settle();
  assert.ok(p.log.styles.length >= 1, 'the style sheet is added');
  assert.match(p.log.styles[0].textContent, /#banner\{display:none !important;--crescent-hid:1\}/);
  assert.deepEqual(bodyInline(p), [['overflow', 'auto', 'important'], ['position', 'static', 'important']]);
  assert.deepEqual(p.log.scrolls, [[0, 300]], 'the scroll position is restored from a negative top');
});

test('a locked page with no banner of ours is left alone', async () => {
  const p = page({selectorsFor: () => ({on: true, selectors: ['#banner']}), matches: {'#banner': null}, elements: [], bodyStyle: LOCK});
  await p.settle();
  assert.deepEqual(p.log.inline, []);
  assert.deepEqual(p.log.scrolls, []);
});

test('an element that is hidden but not by our rule does not unlock the page', async () => {
  // the selector matches an element that reads display:none, but the page's own rule hides it: our marker is not on it
  const p = page({selectorsFor: () => ({on: true, selectors: ['#banner']}), matches: {'#banner': 'banner'}, markHidden: false, elements: [{name: 'banner', id: 'banner', computed: {display: 'none'}}], bodyStyle: LOCK});
  await p.settle();
  assert.deepEqual(p.log.inline, []);
  assert.deepEqual(p.log.scrolls, []);
});

test('an element that carries our marker but does not read display none does not unlock the page', async () => {
  // a page rule with a stronger display wins over ours: the element is on show, so there is no banner to unlock for
  const p = bannerPage({markOnly: true, bodyStyle: LOCK});
  await p.settle();
  assert.deepEqual(p.log.inline, []);
});

test('html and body that are not locked are not touched', async () => {
  const p = bannerPage();
  await p.settle();
  assert.deepEqual(p.log.inline, []);
});

test('either lock counts: overflow hidden alone, and position fixed alone', async () => {
  let p = bannerPage({htmlStyle: {overflow: 'hidden', overflowY: 'hidden'}});
  await p.settle();
  assert.deepEqual(p.log.inline.filter(i => i.element === 'html').map(i => i.key), ['overflow']);
  p = bannerPage({bodyStyle: {position: 'fixed', top: '0px'}});
  await p.settle();
  assert.deepEqual(p.log.inline.filter(i => i.element === 'body').map(i => i.key), ['overflow', 'position']);
  assert.deepEqual(p.log.scrolls, [], 'a top that is not negative restores nothing');
});

test('nothing is done while blocking is off for the page', async () => {
  const p = page({selectorsFor: () => ({on: false, selectors: []}), matches: {'#b': 'b'}, elements: [{name: 'b', id: 'b'}], bodyStyle: LOCK});
  await p.settle();
  assert.deepEqual(p.log.styles, []);
  assert.deepEqual(p.log.inline, []);
  assert.equal(p.log.messages.length, 1, 'it asked once and stopped (no tokens are sent for a page that is off)');
  assert.equal(p.observed.callback, null, 'and it watches nothing');
});

test('main frame only, and only http and https', async () => {
  for (const options of [{top: false}, {protocol: 'file:'}, {protocol: 'chrome:'}]) {
    const p = bannerPage({...options, bodyStyle: LOCK});
    await p.settle();
    assert.deepEqual(p.log.messages, [], JSON.stringify(options));
    assert.deepEqual(p.log.inline, []);
  }
});

test('the generic selectors come with the ids and classes the page has, and nothing else about the page is sent', async () => {
  const p = page({selectorsFor: () => ({on: true, selectors: []}), tokenSelectors: {'#cookie-banner': ['#cookie-banner'], '.gdpr': ['div.gdpr']}, matches: {'#cookie-banner': 'cb'},
    elements: [{name: 'cb', id: 'cookie-banner', classes: ['wide']}, {name: 'other', classes: ['gdpr']}], bodyStyle: LOCK});
  await p.settle();
  const tokens = p.log.messages.find(m => m.t === 'tokens');
  assert.deepEqual([...tokens.tokens].sort(), ['#cookie-banner', '.gdpr', '.wide']);
  for (const message of p.log.messages) assert.ok(['page', 'tokens'].includes(message.t) && Object.keys(message).every(k => ['t', 'tokens'].includes(k)), JSON.stringify(message));
  assert.match(p.log.styles.map(s => s.textContent).join('\n'), /#cookie-banner\{display:none !important/);
  assert.ok(p.log.inline.some(i => i.key === 'overflow'), 'the banner hidden by a generic selector unlocks the page too');
});

test('it hides and never answers: nothing is clicked, submitted or removed', () => {
  assert.doesNotMatch(SOURCE, /\.click\(|\.submit\(|\.remove\(|dispatchEvent|removeChild|innerHTML|fetch\(|XMLHttpRequest|localStorage|document\.cookie/);
});

// ---- the scroll fix is for the banner it hid, not for every lock the page makes afterwards

test('a dialog of the page that opens while the banner stays hidden is not unlocked', async () => {
  const p = bannerPage();                                           // the banner is hidden and the page is not locked
  await p.settle();
  assert.deepEqual(p.log.inline, []);
  p.lock(p.body, LOCK);                                              // seconds later the page opens a modal of its own and locks the scroll
  const modal = p.add({name: 'modal', id: 'modal', classes: ['dialog']});
  p.mutate({added: [modal], changed: [p.body]});
  await p.advance(300);
  assert.deepEqual(p.log.inline, [], 'the banner was seen long ago: this lock is the page\'s');
  p.mutate({changed: [p.el('banner')]});                             // even a change to the banner itself (a class) does not make it new
  await p.advance(300);
  assert.deepEqual(p.log.inline, []);
});

test('a lock that appears after the banner is gone is not unlocked', async () => {
  const p = bannerPage();
  await p.settle();
  p.remove('banner');
  p.lock(p.body, LOCK);
  p.mutate({changed: [p.body]});
  await p.advance(300);
  assert.deepEqual(p.log.inline, []);
});

test('a banner that arrives together with its lock is unlocked, a late one too', async () => {
  const p = page({selectorsFor: () => ({on: true, selectors: ['#late']}), matches: {'#late': 'late'}});
  await p.settle();
  assert.deepEqual(p.log.inline, [], 'nothing yet');
  const late = p.add({name: 'late', id: 'late'});                    // the page inserts its banner and locks the scroll in the same turn
  p.lock(p.body, LOCK);
  p.mutate({added: [late]});
  await p.advance(300);
  assert.deepEqual(bodyInline(p), [['overflow', 'auto', 'important'], ['position', 'static', 'important']]);
  assert.deepEqual(p.log.scrolls, [[0, 300]]);
});

test('once for each banner: a page that locks itself again is not fought, a new banner with a lock is', async () => {
  const p = page({selectorsFor: () => ({on: true, selectors: ['#one', '#two']}), matches: {'#one': 'one', '#two': 'two'}, elements: [{name: 'one', id: 'one'}], bodyStyle: LOCK});
  await p.settle();
  assert.equal(bodyInline(p).length, 2, 'unlocked once');
  p.lock(p.body, LOCK);                                              // the page locks again
  p.mutate({changed: [p.el('one')]});
  await p.advance(300);
  assert.equal(bodyInline(p).length, 2, 'the same banner does not unlock the page a second time');
  const two = p.add({name: 'two', id: 'two'});                       // another banner arrives with the lock
  p.mutate({added: [two]});
  await p.advance(300);
  assert.equal(bodyInline(p).length, 4, 'a new banner is a new reason');
});

// ---- what it reads and what it leaves in the page

test('after the first look it reads only what changed: no rescan of the document, no query of all its elements', async () => {
  const p = page({selectorsFor: () => ({on: true, selectors: ['#a']}), tokenSelectors: {'.late-class': ['.late-class']}, matches: {'#a': 'a'}, elements: [{name: 'a', id: 'a'}]});
  await p.settle();
  assert.equal(p.log.scans.document, 1, 'the whole document is read once, for its ids and classes');
  const scansAfterFirstLook = p.log.scans.selectors;
  for (let i = 0; i < 6; i++) {
    const el = p.add({name: 'n' + i, classes: i === 3 ? ['late-class'] : []});
    p.mutate({added: [el], changed: []});
    await p.advance(300);
  }
  assert.equal(p.log.scans.document, 1, 'six changes later: still one');
  assert.equal(p.log.scans.selectors, scansAfterFirstLook + 1, 'and the document is asked only for the one new selector that arrived with a token, not for all of them');
  const later = p.log.messages.filter(m => m.t === 'tokens');
  assert.deepEqual(later.map(m => [...m.tokens]), [['#a'], ['.late-class']], 'only the new element\'s token is sent');
});

test('what it knows about banners is not left in the page: no attribute on any element, none on its style sheet', async () => {
  const p = bannerPage({bodyStyle: LOCK});
  await p.settle();
  assert.deepEqual(p.log.attributesSet, []);
  assert.deepEqual(p.log.styles.map(s => s.attrs), [{}]);
});

test('it watches the page for ten seconds after the document is done, ids and classes only, and then stops', async () => {
  const p = bannerPage();
  await p.settle();
  assert.deepEqual([...p.observed.options.attributeFilter], ['id', 'class']);
  assert.equal(p.observed.disconnected, false);
  await p.advance(10_300);
  assert.equal(p.observed.disconnected, true);
  const before = p.log.messages.length;
  p.lock(p.body, LOCK);
  p.mutate({added: [p.add({name: 'x', id: 'x'})]});
  await p.advance(300);
  assert.equal(p.log.messages.length, before, 'a change after the ten seconds makes it ask nothing');
  assert.deepEqual(p.log.inline, []);
});

test('a selector the browser rejects does not stop the others from being matched', async () => {
  const p = page({selectorsFor: () => ({on: true, selectors: ['!!bad', '#banner']}), matches: {'#banner': 'banner'}, invalid: ['!!bad'], elements: [{name: 'banner', id: 'banner'}], bodyStyle: LOCK});
  await p.settle();
  assert.equal(bodyInline(p).length, 2);
});

test('a banner that becomes one of ours by changing its class, in the look where the page locks, is unlocked; a changed class is a new token', async () => {
  const p = page({selectorsFor: () => ({on: true, selectors: ['.cookie-popup']}), tokenSelectors: {'.shown': []}, matches: {}, elements: [{name: 'dialog', id: 'dialog', classes: ['plain']}]});
  await p.settle();
  assert.deepEqual(p.log.inline, [], 'nothing matches yet');
  const dialog = p.el('dialog');
  dialog.classList = ['plain', 'shown'];
  p.setMatch('.cookie-popup', 'dialog');                            // the class the page set makes our selector match it
  p.lock(p.body, LOCK);
  p.mutate({changed: [dialog]});
  await p.advance(300);
  assert.deepEqual(bodyInline(p), [['overflow', 'auto', 'important'], ['position', 'static', 'important']]);
  assert.deepEqual(p.log.messages.filter(m => m.t === 'tokens').map(m => [...m.tokens]), [['#dialog', '.plain'], ['.shown']], 'the new class is asked about, only it');
});

// =====================================================================================================================================================================
// Selectors from the index in chrome.storage.local: no message to the worker, and the same hiding as the worker's own answer
// =====================================================================================================================================================================

const WORKER_PATH = process.env.CRESCENT_SERVICE_WORKER || resolve(root, 'chromium/crescent/content_blocking/extension/service_worker.js');
const WORKER_SOURCE = readFileSync(WORKER_PATH, 'utf8');
const STATE_KEY = 'crescentBlocking';
const INDEX_KEY = 'ch:i';
// Which of the 64 tables a domain's exceptions are in, worked out here and not by the extension.
const xKey = domain => 'ch:x:' + [...domain].reduce((hash, c) => (hash * 31 + c.charCodeAt(0)) % 2 ** 32, 0) % 64;
const X_KEYS = Array.from({length: 64}, (_, n) => 'ch:x:' + n);
const stateOn = (extra = {}) => ({v: 1, adsAndTrackers: true, cookieBanners: true, sitesOff: [], narrowSites: [], session: 's', seq: 1, ...extra});

// The real service worker, run on a storage of its own (a Map). Its install writes the hiding index there; `selectorsFor` is its own answer to a page that asks, which is the oracle
// the page's hiding is compared with. `snapshots` (an array) receives a copy of the storage after each write the worker makes to it, for tests that read between the writes.
async function runWorker(hiding, {storage = new Map(), sha = 'v1', sequence = 1, snapshots = null} = {}) {
  if (!storage.has(STATE_KEY)) storage.set(STATE_KEY, stateOn());
  const area = (map, tracked) => ({
    get: async key => {
      if (key === null) return Object.fromEntries(map);
      const out = {};
      for (const name of [].concat(key)) if (map.has(name)) out[name] = structuredClone(map.get(name));
      return out;
    },
    getKeys: async () => [...map.keys()],
    set: async values => { for (const [k, v] of Object.entries(values)) map.set(k, structuredClone(v)); if (tracked && snapshots && Object.keys(values).some(k => k.startsWith('ch:'))) snapshots.push(new Map(map)); },
    remove: async key => { for (const k of [].concat(key)) map.delete(k); if (tracked && snapshots && [].concat(key).some(k => k.startsWith('ch:'))) snapshots.push(new Map(map)); },
  });
  const files = {'lists-manifest.json': {format: 'chromium-dnr-1', sequence, lists: [{file: 'hiding-cookie-banners.json', name: 'cookie-banners-hiding', ruleCount: 0, sha256: sha}]},
    'hiding-cookie-banners.json': hiding};
  const none = {addListener() {}};
  const chrome = {runtime: {id: 'blocker', getURL: name => 'chrome-extension://blocker/' + name, onMessage: none, onInstalled: none, onStartup: none},
    storage: {local: area(storage, true), session: area(new Map(), false), onChanged: none},
    declarativeNetRequest: {getDynamicRules: async () => [], updateDynamicRules: async () => {}, isRegexSupported: async () => ({isSupported: true})}};
  const context = {chrome, fetch: async url => ({json: async () => structuredClone(files[url.split('/').pop()])}), console: {warn() {}}, URL, JSON, Promise, Set, Map, Array, Object, Number,
    String, Boolean, Error, RegExp, Math};
  vm.createContext(context);
  vm.runInContext(WORKER_SOURCE, context, {filename: 'service_worker.js'});
  for (let i = 0; i < 20000; i++) {
    await new Promise(r => setImmediate(r));
    if (i > 3 && !vm.runInContext('running || indexing', context)) break;
  }
  const answer = (host, tokens) => context.selectorsFor(host, tokens).then(reply => JSON.parse(JSON.stringify(reply)));
  return {storage, selectorsFor: answer};
}

const HIDING = {
  noHiding: ['nohide.example'], noGeneric: ['plain.example'], genericAlways: ['.always-a', '#always-b', '.shared'],
  sites: {'site.example': ['#site-banner', '.site-wide', '.shared'], 'sub.site.example': ['#sub-only'], 'both.example': ['#both'], 'plain.example': ['#plain-site'], 'nohide.example': ['#never']},
  exceptions: {'site.example': ['#onetrust'], 'excepted.example': ['.x-one', '.x-two'], 'both.example': ['#nope'], 'sub.site.example': ['.always-a']},
  genericByToken: {'#cookies': ['#cookies', 'div#cookies'], '.consent': ['.consent', 'p.consent'], '#onetrust': ['#onetrust'], '.x-one': ['.x-one'], '.x-two': ['.x-two', '.shared'],
    '#nope': ['#nope', '.shared']},
};
const HOSTS = ['site.example', 'www.site.example', 'sub.site.example', 'deep.sub.site.example', 'a.b.site.example', 'excepted.example', 'both.example', 'nohide.example', 'sub.nohide.example',
  'plain.example', 'www.plain.example', 'other.example', 'example', '203.0.113.9', 'xn--e1afmkfd.example', 'SITE.EXAMPLE', 'Sub.Site.Example', 'WWW.PLAIN.EXAMPLE', 'site.example.',
  'sub.site.example.', 'nohide.example.', 'constructor', '__proto__', 'toString', 'a.constructor', 'valueOf.example'];
const TOKENS = ['#cookies', '.consent', '#onetrust', '.x-one', '.x-two', '#nope', '.nothing-here', '#also-nothing'];

// A page on `host` with the elements that give it `tokens`, whose storage is `store` and whose worker is `oracle` (answers a message the way the worker does).
const tokenElements = tokens => tokens.map((token, i) => (token[0] === '#' ? {name: 't' + i, id: token.slice(1)} : {name: 't' + i, classes: [token.slice(1)]}));
const indexedPage = (store, oracle, host, tokens = [], extra = {}) => page({hostname: host, store, elements: tokenElements(tokens), ...extra,
  onMessage: message => (message.t === 'page' ? oracle.selectorsFor(host, null) : oracle.selectorsFor(host, message.tokens))});

// What the worker would have it hide: the answer to the page's own question, then to the question about its tokens, the second without what the first named. Order included.
async function expectedHiding(oracle, host, tokens) {
  const first = await oracle.selectorsFor(host, null);
  const second = tokens.length ? await oracle.selectorsFor(host, tokens) : {selectors: []};
  return {on: first.on, first: first.selectors, second: second.selectors.filter(selector => !first.selectors.includes(selector))};
}

test('with the index in storage a page makes no message to the worker, and hides what the worker answers for the same host and tokens, on every kind of host', async () => {
  const oracle = await runWorker(HIDING);
  let hiddenAnywhere = 0;
  for (const host of HOSTS) {
    const want = await expectedHiding(oracle, host, TOKENS);
    const p = indexedPage(oracle.storage, oracle, host, TOKENS);
    await p.settle();
    assert.deepEqual(p.log.messages, [], `${host}: no message to the worker for the page or for its tokens`);
    assert.deepEqual(p.hiddenSelectors(), [...want.first, ...want.second], host);
    hiddenAnywhere += p.hiddenSelectors().length;
  }
  assert.ok(hiddenAnywhere > 20, 'the fixture hides something: ' + hiddenAnywhere);
});

test('what it hides, host by host: the domain chain, the exceptions, noHiding, noGeneric', async () => {
  const oracle = await runWorker(HIDING);
  const hides = async (host, tokens = TOKENS) => { const p = indexedPage(oracle.storage, oracle, host, tokens); await p.settle(); return p.hiddenSelectors(); };
  assert.deepEqual((await hides('site.example', [])), ['.always-a', '#always-b', '.shared', '#site-banner', '.site-wide'], 'generic always, then the site\'s own, each once');
  assert.deepEqual((await hides('sub.site.example', [])), ['#always-b', '.shared', '#sub-only', '#site-banner', '.site-wide'], 'the chain: the subdomain\'s and the parent\'s, minus the subdomain\'s exception');
  assert.ok(!(await hides('site.example')).includes('#onetrust'), 'an exception of the domain removes a generic selector that goes with a token');
  assert.ok((await hides('other.example')).includes('#onetrust'), 'on another host the same token hides it');
  assert.deepEqual(await hides('excepted.example'), ['.always-a', '#always-b', '.shared', '#cookies', 'div#cookies', '.consent', 'p.consent', '#onetrust', '#nope'], 'x-one and x-two are excepted here');
  assert.deepEqual(await hides('nohide.example'), [], 'noHiding hides nothing, not even its own selectors');
  assert.deepEqual(await hides('deep.sub.nohide.example'), [], 'and so does a subdomain of it');
  assert.deepEqual(await hides('plain.example'), ['#plain-site'], 'noGeneric: the site\'s own selectors only, no generic ones and none by token');
  assert.deepEqual(await hides('www.plain.example'), ['#plain-site'], 'a subdomain is in the chain of its parent: the same');
});

test('what a page reads: one read for the page (the mirror, the index, the generic key, the exceptions and the keys of its domain chain), one for each look at its tokens', async () => {
  const oracle = await runWorker(HIDING);
  const p = indexedPage(oracle.storage, oracle, 'a.sub.site.example', ['#cookies', '.consent']);
  await p.settle();
  assert.deepEqual(p.log.reads, [
    [STATE_KEY, INDEX_KEY, 'ch:g', ...new Set(['a.sub.site.example', 'sub.site.example', 'site.example', 'example'].map(xKey)), 'ch:s:a.sub.site.example', 'ch:s:sub.site.example', 'ch:s:site.example', 'ch:s:example'],
    [STATE_KEY, INDEX_KEY, 'ch:t:#cookies', 'ch:t:.consent'],
  ]);
  const late = p.add({name: 'late', classes: ['x-two']});
  p.mutate({added: [late]});
  await p.advance(300);
  assert.deepEqual(p.log.reads[2], [STATE_KEY, INDEX_KEY, 'ch:t:.x-two'], 'a later look asks only about its new token');
  assert.deepEqual(p.log.messages, []);
  assert.ok(p.hiddenSelectors().includes('.x-two'));
});

test('blocking off: the switch, a site in the list, and every host under it; it hides nothing, watches nothing, and asks nobody', async () => {
  const oracle = await runWorker(HIDING);
  const withState = state => { const storage = new Map(oracle.storage); storage.set(STATE_KEY, stateOn(state)); return storage; };
  for (const [state, host, off] of [
    [{cookieBanners: false}, 'site.example', true],
    [{sitesOff: ['site.example']}, 'site.example', true],
    [{sitesOff: ['site.example']}, 'www.site.example', true],
    [{sitesOff: ['site.example']}, 'sub.site.example', true],
    [{sitesOff: ['site.example']}, 'mysite.example', false],
    [{sitesOff: ['site.example'], narrowSites: undefined}, 'sub.site.example', false],      // written by a browser from before narrowSites
    [{sitesOff: ['site.example'], narrowSites: undefined}, 'www.site.example', true],
    [{sitesOff: ['gov.uk'], narrowSites: ['gov.uk']}, 'www.gov.uk', true],
    [{sitesOff: ['gov.uk'], narrowSites: ['gov.uk']}, 'gov.uk', true],
    [{sitesOff: ['gov.uk'], narrowSites: ['gov.uk']}, 'service.gov.uk', false],
    [{sitesOff: ['gov.uk'], narrowSites: ['gov.uk']}, 'www.service.gov.uk', false],
    [{sitesOff: ['sub.site.example']}, 'site.example', false],
    [{sitesOff: ['other.example', 'site.example']}, 'SITE.example'.toLowerCase(), true],
    [{sitesOff: ['not a host', 5, null]}, 'site.example', false],
    [{adsAndTrackers: false}, 'site.example', false],
  ]) {
    const p = indexedPage(withState(state), oracle, host, TOKENS, {bodyStyle: LOCK});
    await p.settle();
    assert.deepEqual(p.log.messages, [], JSON.stringify([state, host]));
    assert.equal(p.log.styles.length === 0, off, JSON.stringify([state, host]));
    assert.equal(p.observed.callback === null, off, 'a page that is off watches nothing: ' + JSON.stringify([state, host]));
    const worker = await runWorker(HIDING, {storage: withState(state)});
    assert.equal((await worker.selectorsFor(host, null)).on, !off, 'the worker says the same: ' + JSON.stringify([state, host]));
  }
  // off with no index at all: the worker would say off too, so nobody is asked
  const p = indexedPage(new Map([[STATE_KEY, stateOn({cookieBanners: false})]]), oracle, 'site.example', TOKENS);
  await p.settle();
  assert.deepEqual(p.log.messages, []);
  assert.deepEqual(p.log.styles, []);
});

test('the list of sites is read as the worker reads it: only valid host names, no more than 500 of the sorted list', async () => {
  const oracle = await runWorker(HIDING);
  const sites = []; for (let i = 0; i < 600; i++) sites.push(`s${String(i).padStart(3, '0')}.example`);
  const invalid = Array.from({length: 100}, (_, i) => '!not a host ' + i);                 // these sort before the names, and are not hosts: they must not use up the cap
  const storage = new Map(oracle.storage); storage.set(STATE_KEY, stateOn({sitesOff: [...invalid, ...sites, 'site.example', '[::1]']}));
  // 'site.example' sorts after the 600 names starting with "s0", so it is cut off by the cap, and the page is on; s499 is the last one kept
  for (const [host, off] of [['s499.example', true], ['s500.example', false], ['site.example', false], ['[::1]', false]]) {
    const p = indexedPage(storage, oracle, host, []);
    await p.settle();
    assert.equal(p.log.styles.length === 0 && p.log.messages.length === 0, off, host);
  }
  const worker = await runWorker(HIDING, {storage: new Map(storage)});
  assert.equal((await worker.selectorsFor('s499.example', null)).on, false);
  assert.equal((await worker.selectorsFor('s500.example', null)).on, true);
});

test('a host with no entry and a page with no tokens known to the list hides only what is generic always, and the tokens it does not know cost one read and nothing more', async () => {
  const oracle = await runWorker(HIDING);
  const p = indexedPage(oracle.storage, oracle, 'other.example', ['.nothing-here', '#also-nothing']);
  await p.settle();
  assert.deepEqual(p.hiddenSelectors(), ['.always-a', '#always-b', '.shared']);
  assert.equal(p.log.reads.length, 2);
  assert.deepEqual(p.log.messages, []);
});

test('noHiding and noGeneric pages read the index once and never look up a token', async () => {
  const oracle = await runWorker(HIDING);
  for (const host of ['nohide.example', 'plain.example']) {
    const p = indexedPage(oracle.storage, oracle, host, TOKENS);
    await p.settle();
    assert.equal(p.log.reads.length, 1, host);
    assert.deepEqual(p.log.messages, [], host);
  }
});

test('the banner the index names is hidden and the scroll unlocked, with no message to the worker', async () => {
  const oracle = await runWorker(HIDING);
  const p = indexedPage(oracle.storage, oracle, 'site.example', [], {elements: [{name: 'banner', id: 'site-banner'}], matches: {'#site-banner': 'banner'}, bodyStyle: LOCK});
  await p.settle();
  assert.deepEqual(bodyInline(p), [['overflow', 'auto', 'important'], ['position', 'static', 'important']]);
  assert.deepEqual(p.log.messages, []);
});

// ---- no usable index: ask the worker, once, as before

test('no index, a stale or unknown format, a damaged index, a failing read, or no storage at all: the page asks the worker once and hides what it answers', async () => {
  const oracle = await runWorker(HIDING);
  const good = oracle.storage;
  const without = (...names) => { const m = new Map(good); for (const n of names) m.delete(n); return m; };
  const withValue = (name, value) => { const m = new Map(good); m.set(name, value); return m; };
  const cases = {
    'no index at all': {store: new Map([[STATE_KEY, stateOn()]])},
    'an empty storage': {store: new Map()},
    'the index key missing': {store: without(INDEX_KEY)},
    'an index of an older format': {store: withValue(INDEX_KEY, {...good.get(INDEX_KEY), format: 'ch1'})},
    'an index of a newer format': {store: withValue(INDEX_KEY, {...good.get(INDEX_KEY), format: 'ch4'})},
    'an index with no version': {store: withValue(INDEX_KEY, {format: 'ch3'})},
    'an index that is a string': {store: withValue(INDEX_KEY, 'ch3')},
    'an index that is null': {store: withValue(INDEX_KEY, null)},
    'no generic key': {store: without('ch:g')},
    'a generic key that is not one': {store: withValue('ch:g', {a: 'x', h: [], n: []})},
    'a generic key whose selectors are not strings': {store: withValue('ch:g', {a: [1], h: [], n: []})},
    'no exceptions key': {store: without(xKey('site.example'))},
    'no table for a domain with no exceptions (missing is damage, not "none")': {store: without(xKey('example'))},
    'an exceptions key that is a string': {store: withValue(xKey('site.example'), 'junk')},
    'an exceptions key with no table': {store: withValue(xKey('site.example'), {l: [], d: []})},
    'an exception list that is not a list of strings': {store: withValue(xKey('site.example'), {l: [[1]], d: {'site.example': 0, 'sub.site.example': 0}})},
    'an exception that points nowhere': {store: withValue(xKey('site.example'), {l: [], d: {'site.example': 3, 'sub.site.example': 3}})},
    'a site value that is a string': {store: withValue('ch:s:sub.site.example', 'junk')},
    'a site value whose selectors are not strings': {store: withValue('ch:s:site.example', {s: ['#ok', 7]})},
    'a site value with no selectors': {store: withValue('ch:s:site.example', {})},
    'a site value that is null': {store: withValue('ch:s:site.example', null)},
    'a read that fails': {readFails: true},
    'no chrome.storage': {noStorage: true},
  };
  for (const [name, options] of Object.entries(cases)) {
    const host = 'sub.site.example';
    const want = await oracle.selectorsFor(host, null);
    const p = indexedPage(options.store || good, oracle, host, [], options);
    await p.settle();
    assert.deepEqual(p.log.messages.map(m => JSON.stringify(m)), ['{"t":"page"}'], name);
    assert.deepEqual(p.hiddenSelectors(), want.selectors, name);
  }
});

test('a page that fell back keeps asking the worker for its tokens (no mixing of the two sources), one message for each look', async () => {
  const oracle = await runWorker(HIDING);
  const p = indexedPage(new Map(), oracle, 'other.example', ['#cookies']);
  await p.settle();
  assert.deepEqual(p.log.messages.map(m => m.t), ['page', 'tokens']);
  assert.deepEqual(p.log.reads.length, 1, 'it read the storage once, for the page');
  assert.deepEqual(p.hiddenSelectors(), [...(await oracle.selectorsFor('other.example', null)).selectors, '#cookies', 'div#cookies']);
});

// ---- a page that reads while the worker writes

test('a look at tokens that finds the index gone asks the worker for that look alone, and the next look reads the storage again', async () => {
  const oracle = await runWorker(HIDING);
  const gone = new Map(oracle.storage); gone.delete(INDEX_KEY);
  let reads = 0;
  const p = indexedPage(() => (reads++ === 1 ? gone : oracle.storage), oracle, 'other.example', ['#cookies']);
  await p.settle();
  assert.deepEqual(p.log.messages.map(m => m.t), ['tokens'], 'the page was read from the index, the first look at tokens found it gone');
  assert.ok(p.hiddenSelectors().includes('div#cookies'));
  const late = p.add({name: 'late', classes: ['consent']});
  p.mutate({added: [late]});
  await p.advance(300);
  assert.deepEqual(p.log.messages.map(m => m.t), ['tokens'], 'the index is back: the next look needs no message');
  assert.ok(p.hiddenSelectors().includes('p.consent'));
});

test('a look at tokens that finds the index of another version asks the worker: a token key of the new list is not mixed with the exceptions of the old', async () => {
  // v1: no generic selector for "#onetrust", and no exception. v2: one, and site.example is excepted from it. A page that began on v1 and read its tokens from v2 would hide #onetrust,
  // which neither version does.
  const v1 = {...structuredClone(HIDING), exceptions: {}, genericByToken: {}};
  const v2 = structuredClone(HIDING);
  const old = await runWorker(v1);
  const next = await runWorker(v2, {sha: 'v2', sequence: 2});
  assert.ok(!(await old.selectorsFor('site.example', ['#onetrust'])).selectors.includes('#onetrust'));
  assert.ok(!(await next.selectorsFor('site.example', ['#onetrust'])).selectors.includes('#onetrust'));
  let reads = 0;
  const p = indexedPage(() => (reads++ === 0 ? old.storage : next.storage), next, 'site.example', ['#onetrust']);
  await p.settle();
  assert.deepEqual(p.log.messages.map(m => m.t), ['tokens'], 'the version changed between the two reads');
  assert.ok(!p.hiddenSelectors().includes('#onetrust'), p.hiddenSelectors().join(' '));
  assert.ok(p.hiddenSelectors().includes('#site-banner'), 'what the page read from v1 stays hidden');
});

test('a page that reads between any two writes of an update, in any order of its two reads: it never throws, never loops, and hides only what the old or the new list hides there', async () => {
  const v1 = structuredClone(HIDING);
  const v2 = structuredClone(HIDING);
  for (let i = 0; i < 2300; i++) v2.sites[`filler${i}.example`] = [`#filler${i}`];       // three chunks of keys to write
  delete v2.sites['sub.site.example'];                                                    // a domain that leaves
  delete v2.genericByToken['.consent'];                                                   // a token that leaves
  v2.sites['site.example'] = ['#site-banner', '#site-new'];
  v2.exceptions['site.example'] = ['#onetrust', '#cookies'];                              // a new exception for a token that both lists know
  v2.genericByToken['#fresh'] = ['#fresh'];
  const snapshots = [];
  const storage = new Map();
  const old = await runWorker(v1, {storage});
  snapshots.push(new Map(storage));                                                       // the moment before the update
  const next = await runWorker(v2, {storage, sha: 'v2', sequence: 2, snapshots});
  assert.ok(snapshots.length >= 6, 'the update is several writes: ' + snapshots.length);
  assert.equal(next.storage.get(INDEX_KEY).version, 'ch3:2:v2');
  const tokens = [...TOKENS, '#fresh'];
  const fresh = await runWorker(v2, {sha: 'v2', sequence: 2});
  for (const host of ['site.example', 'sub.site.example', 'other.example', 'plain.example']) {
    const names = new Set();
    for (const worker of [old, fresh]) for (const q of [null, tokens]) for (const selector of (await worker.selectorsFor(host, q)).selectors) names.add(selector);
    for (let i = 0; i < snapshots.length; i++) {
      for (let j = i; j < snapshots.length; j++) {
        const p = indexedPage(n => (n === 0 ? snapshots[i] : snapshots[j]), fresh, host, tokens);
        await p.settle();
        const where = `${host}: page read after write ${i}, tokens after write ${j}`;
        assert.ok(p.log.messages.length <= 2, `${where}: at most one message for the page and one for the tokens, not a loop (${p.log.messages.length})`);
        for (const selector of p.hiddenSelectors()) assert.ok(names.has(selector), `${where}: ${selector} is named by neither version`);
        if (i === 0 && j === 0) assert.deepEqual(p.log.messages, [], 'before the update, the index is whole');
        assert.ok(p.log.reads.length <= 2, where);
      }
    }
  }
});

test('the index is gone for the whole of the update (from the first write to the last): every page that reads in between asks the worker', async () => {
  const v2 = structuredClone(HIDING);
  for (let i = 0; i < 2300; i++) v2.sites[`filler${i}.example`] = [`#filler${i}`];
  const storage = new Map();
  await runWorker(HIDING, {storage});
  const snapshots = [];
  const next = await runWorker(v2, {storage, sha: 'v2', sequence: 2, snapshots});
  const hasIndex = snapshots.map(snapshot => snapshot.has(INDEX_KEY));
  assert.deepEqual(hasIndex, [...hasIndex.slice(0, -1).map(() => false), true], 'only the last write brings the index back, the first took it away');
  for (const snapshot of snapshots.slice(0, -1)) {
    const p = indexedPage(snapshot, next, 'site.example', []);
    await p.settle();
    assert.deepEqual(p.log.messages.map(m => m.t), ['page']);
  }
});

// ---- the real list

test('on the real hiding list: the index the worker writes gives every host and token the page looks up the same selectors the worker would answer', async () => {
  const hiding = JSON.parse(readFileSync(resolve(root, 'chromium/crescent/content_blocking/extension/hiding-cookie-banners.json'), 'utf8'));
  const oracle = await runWorker(hiding);
  const index = oracle.storage.get(INDEX_KEY);
  // the budget (counted from the real list): chrome.storage.local allows 10 MB (QUOTA_BYTES) without the unlimitedStorage permission, and counts a key's name and its JSON value
  const keys = [...oracle.storage.keys()].filter(k => k.startsWith('ch:'));
  const bytes = keys.reduce((sum, k) => sum + k.length + JSON.stringify(oracle.storage.get(k)).length, 0);
  assert.equal(keys.length, index.sites + index.tokens + 66, 'the sites, the tokens, the index, the generic key and the 64 tables of exceptions');
  const tables = X_KEYS.map(k => JSON.stringify(oracle.storage.get(k)).length);
  assert.ok(Math.max(...tables) < 3000, 'a table of exceptions, of which a page reads a few: ' + Math.max(...tables));
  assert.ok(keys.length < 40000 && bytes < 2_500_000, `${keys.length} keys, ${bytes} bytes`);
  const manifest = JSON.parse(readFileSync(resolve(root, 'chromium/crescent/content_blocking/extension/manifest.json'), 'utf8'));
  assert.deepEqual(manifest.permissions, ['declarativeNetRequest', 'storage'], 'no unlimitedStorage is needed');
  assert.equal(manifest.web_accessible_resources, undefined, 'nothing of the extension is readable by a page');
  const domains = [...new Set([...Object.keys(hiding.sites), ...Object.keys(hiding.exceptions), ...hiding.noGeneric, ...hiding.noHiding])].sort();
  const sample = domains.filter((_, i) => i % 40 === 0);
  const hosts = [...sample, ...sample.slice(0, 80).map(d => 'www.' + d), ...sample.slice(0, 40).map(d => 'sub.deep.' + d), 'unlisted.example', 'localhost', '192.0.2.1', ...hiding.noGeneric,
    ...Object.keys(hiding.exceptions).slice(0, 30), ...sample.slice(0, 40).map(d => d.toUpperCase()), ...sample.slice(40, 80).map(d => d + '.'), 'constructor', '__proto__', 'toString'];
  const tokenNames = Object.keys(hiding.genericByToken).sort();
  const tokenSample = tokenNames.filter((_, i) => i % 97 === 0);
  const tokens = [...tokenSample.slice(0, 120), '#zzz-not-in-the-list', '.zzz-not-in-the-list', ...tokenNames.slice(0, 5), '#cookies', '.cookie'];
  assert.ok(hosts.length > 250 && tokens.length > 100, `${hosts.length} hosts, ${tokens.length} tokens`);
  let hid = 0, withTokens = 0;
  for (const host of hosts) {
    const want = await expectedHiding(oracle, host, tokens);
    const p = indexedPage(oracle.storage, oracle, host, tokens);
    await p.settle();
    assert.deepEqual(p.log.messages, [], host);
    assert.deepEqual(p.hiddenSelectors(), [...want.first, ...want.second], host);
    hid += want.first.length; withTokens += want.second.length;
  }
  assert.ok(hid > 2000 && withTokens > 100, `${hid} page selectors, ${withTokens} by token`);
});

// ---- what a look at tokens keeps from the worker's behaviour

test('a switch turned off while the page is open stops the generic selectors for new tokens, as the worker\'s answer did (the index is read with the mirror each look)', async () => {
  const oracle = await runWorker(HIDING);
  const off = new Map(oracle.storage); off.set(STATE_KEY, stateOn({cookieBanners: false}));
  let reads = 0;
  const p = indexedPage(() => (reads++ === 0 ? oracle.storage : off), oracle, 'other.example', ['#cookies']);
  await p.settle();
  assert.deepEqual(p.hiddenSelectors(), ['.always-a', '#always-b', '.shared'], 'the page was on: what it named stays, the tokens found it off');
  assert.deepEqual(p.log.messages, []);
  const sitesOff = new Map(oracle.storage); sitesOff.set(STATE_KEY, stateOn({sitesOff: ['other.example']}));
  reads = 0;
  const q = indexedPage(() => (reads++ === 0 ? oracle.storage : sitesOff), oracle, 'www.other.example', ['.consent']);
  await q.settle();
  assert.ok(!q.hiddenSelectors().includes('.consent'), 'a site turned off while the page is open: ' + q.hiddenSelectors().join(' '));
});

test('tokens are asked about as the worker accepts them: not those of 120 characters or more, and no more than 5,000 in one look', async () => {
  const oracle = await runWorker(HIDING);
  const many = Array.from({length: 5100}, (_, i) => 'c' + i);
  const p = page({hostname: 'other.example', store: oracle.storage, elements: [{name: 'long', id: 'x'.repeat(130), classes: ['consent', ...many]}]});
  await p.settle();
  const keys = p.log.reads[1];
  assert.ok(!keys.some(k => k.length > 'ch:t:#'.length + 119), 'a 130 character id is not looked up');
  assert.equal(keys.length, 2 + 5000, 'the mirror, the index and 5,000 tokens');
  assert.ok(keys.includes('ch:t:.consent'));
});

test('a value of its own keys that is not what the worker writes is damage: it is not used, the page asks the worker, and nothing throws', async () => {
  const oracle = await runWorker(HIDING);
  const damaged = new Map(oracle.storage);
  damaged.set('ch:t:#cookies', {not: 'an array'});
  damaged.set('ch:t:.consent', null);
  damaged.set('ch:t:.x-one', ['ok', 4]);
  // the keys of the page are right: it is read from the index, and each look at damaged tokens is asked of the worker, the look at a right token is not
  const p = indexedPage(damaged, oracle, 'other.example', ['#cookies']);
  await p.settle();
  assert.deepEqual(p.log.messages.map(m => m.t), ['tokens']);
  assert.deepEqual(p.hiddenSelectors(), ['.always-a', '#always-b', '.shared', '#cookies', 'div#cookies'], 'what the worker answers');
  for (const token of ['.consent', '.x-one']) {
    const q = indexedPage(damaged, oracle, 'other.example', [token]);
    await q.settle();
    assert.deepEqual(q.log.messages.map(m => m.t), ['tokens'], token);
  }
  const fine = indexedPage(damaged, oracle, 'other.example', ['#onetrust']);
  await fine.settle();
  assert.deepEqual(fine.log.messages, [], 'a token whose key is right is read');
});

test('a key that is missing hides less and never more: each one removed in turn, for every host and token of the fixture, the page hides a part of what the worker answers', async () => {
  const oracle = await runWorker(HIDING);
  const keys = [...oracle.storage.keys()].filter(k => k.startsWith('ch:s:') || k.startsWith('ch:t:'));
  assert.ok(keys.length >= 10, String(keys.length));
  for (const host of HOSTS) {
    const want = await expectedHiding(oracle, host, TOKENS);
    const all = new Set([...want.first, ...want.second]);
    for (const key of keys) {
      const storage = new Map(oracle.storage); storage.delete(key);
      const p = indexedPage(storage, oracle, host, TOKENS);
      await p.settle();
      for (const selector of p.hiddenSelectors()) assert.ok(all.has(selector), `${host} without ${key}: ${selector}`);
    }
  }
});

test('the exceptions cannot be lost on their own: with the tables gone the page asks the worker, and with it present the exceptions of a domain with no selectors of its own apply', async () => {
  const oracle = await runWorker(HIDING);
  const gone = new Map(oracle.storage); for (const key of X_KEYS) gone.delete(key);
  for (const host of ['site.example', 'excepted.example', 'sub.site.example', 'both.example']) {
    const want = await expectedHiding(oracle, host, TOKENS);
    const p = indexedPage(gone, oracle, host, TOKENS);
    await p.settle();
    assert.equal(p.log.messages[0].t, 'page', host);
    assert.deepEqual(p.hiddenSelectors(), [...want.first, ...want.second], host + ': what the worker answers');
  }
  assert.ok(!oracle.storage.has('ch:s:excepted.example'), 'excepted.example has exceptions and no selectors: its exceptions are in a table, not in a key that can be lost alone');
  const p = indexedPage(oracle.storage, oracle, 'excepted.example', TOKENS);
  await p.settle();
  assert.ok(!p.hiddenSelectors().includes('.x-one') && !p.hiddenSelectors().includes('.x-two'));
  assert.deepEqual(p.log.messages, []);
});

test('a selector that two tokens share is hidden once, not twice', async () => {
  const hiding = {noHiding: [], noGeneric: [], genericAlways: [], sites: {}, exceptions: {}, genericByToken: {'#a': ['.shared-by-two', '#a'], '.b': ['.shared-by-two', '.b']}};
  const oracle = await runWorker(hiding);
  const p = indexedPage(oracle.storage, oracle, 'other.example', ['#a', '.b']);
  await p.settle();
  assert.deepEqual(p.hiddenSelectors(), ['.shared-by-two', '#a', '.b']);
  assert.deepEqual(p.hiddenSelectors(), (await oracle.selectorsFor('other.example', ['#a', '.b'])).selectors);
});

// ---- ch:x: the rule the worker applies to the whole table, applied to the domains a page reads

test('a ch:x reference the worker would refuse is refused by the page for the domains it reads (an integer that is an index into the lists, a list of strings there), and a table damaged elsewhere is not the page\'s business', async () => {
  const oracle = await runWorker(HIDING);
  const key = xKey('site.example');
  const table = oracle.storage.get(key);
  assert.equal(table.d['site.example'], 0);
  assert.ok(table.l.length < 99);
  const withTable = change => { const copy = structuredClone(table); change(copy); const storage = new Map(oracle.storage); storage.set(key, copy); return storage; };
  for (const [name, change] of [
    ['a reference that is a string', t => { t.d['site.example'] = '0'; }],
    ['a reference that is not an integer', t => { t.d['site.example'] = 0.5; }],
    ['a reference below zero', t => { t.d['site.example'] = -1; }],
    ['a reference past the lists', t => { t.d['site.example'] = t.l.length; }],
    ['a reference that is null', t => { t.d['site.example'] = null; }],
    ['a reference that is true', t => { t.d['site.example'] = true; }],
    ['a list that is not an array', t => { t.l[0] = 'x'; }],
    ['a list with a selector that is not a string', t => { t.l[0] = ['#onetrust', 5]; }],
    ['lists that are an object', t => { t.l = {}; }],
    ['a d that is an array', t => { t.d = []; }],
  ]) {
    const want = await expectedHiding(oracle, 'site.example', []);
    const p = indexedPage(withTable(change), oracle, 'site.example', []);
    await p.settle();
    assert.deepEqual(p.log.messages.map(m => m.t), ['page'], name);
    assert.deepEqual(p.hiddenSelectors(), want.first, name + ': what the worker answers');
  }
  // damage that is in a domain the page does not read: the page uses the table; the worker would rewrite it at its next check
  const elsewhere = withTable(t => { t.d['excepted.example'] = 99; });
  const p = indexedPage(elsewhere, oracle, 'site.example', ['#onetrust']);
  await p.settle();
  assert.deepEqual(p.log.messages, []);
  assert.ok(!p.hiddenSelectors().includes('#onetrust'), 'the exception of site.example still applies');
});

test('an exception for a domain named __proto__ or constructor is applied, and the page and the worker agree', async () => {
  const hiding = structuredClone(HIDING);
  hiding.genericAlways = ['#p', '#c', '.keep'];
  hiding.exceptions = JSON.parse('{"__proto__": ["#p"], "constructor": ["#c"], "site.example": ["#onetrust"]}');
  hiding.sites = JSON.parse('{"__proto__": ["#own-proto"], "toString": ["#own-tostring"]}');
  const oracle = await runWorker(hiding);
  for (const host of ['__proto__', 'constructor', 'a.__proto__', 'toString', 'valueOf', 'site.example']) {
    const want = await expectedHiding(oracle, host, []);
    const p = indexedPage(oracle.storage, oracle, host, []);
    await p.settle();
    assert.deepEqual(p.log.messages, [], host);
    assert.deepEqual(p.hiddenSelectors(), want.first, host);
  }
  const proto = indexedPage(oracle.storage, oracle, '__proto__', []);
  await proto.settle();
  assert.deepEqual(proto.hiddenSelectors(), ['#c', '.keep', '#own-proto'], 'the exception of "__proto__" applies on it, and its own selector is hidden');
});
