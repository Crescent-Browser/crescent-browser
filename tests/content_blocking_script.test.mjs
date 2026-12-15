// Copyright 2026 Crescent Authors. MIT License.
// The rules of the cookie-banner content script (chromium/crescent/content_blocking/extension/content_script.js), run against a small stand-in for a page: D3 of
// docs/plans/content-blocking-desktop.md. It hides what it is told to hide and never answers a banner; it undoes a scroll lock only for a banner it has just seen
// hidden by its own rule (the lock present in that same look), once for each banner, and only on `html` or `body` that are locked; it does nothing while blocking is
// off for the page; it works in the main frame only; it asks the service worker for nothing but the page's address and the ids and classes the page has; and after
// the first look it reads only what the page changed.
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
function page({selectorsFor = () => ({on: true, selectors: []}), tokenSelectors = {}, markHidden = true, markOnly = false, protocol = 'https:', top = true, elements = [], bodyStyle = {},
  htmlStyle = {}, matches = {}, invalid = []} = {}) {
  const log = {messages: [], styles: [], scrolls: [], inline: [], attributesSet: [], scans: {document: 0, selectors: 0}};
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
    const answer = message.t === 'page' ? selectorsFor(message) : {on: true, selectors: message.tokens.flatMap(t => tokenSelectors[t] || [])};
    queueMicrotask(() => callback(answer));
  }}};
  const window = {scrollTo: (x, y) => log.scrolls.push([x, y])};
  window.top = top ? window : {};
  const context = {
    window, document, chrome, location: {protocol, hostname: 'fixture.example'},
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
  return {
    log, body, html, observed, settle,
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
