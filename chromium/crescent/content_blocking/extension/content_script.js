// Copyright 2026 Crescent Authors. MIT License.
// Crescent Blocking: the content script. It hides cookie banners (never answers them) and undoes the scroll lock a banner it hid leaves behind.
//
// Written from the rules of docs/plans/content-blocking-desktop.md, D3:
//   - main frame only, from document start; it acts only while the browser says blocking is on for this page (the switch and the list of sites with blocking
//     off are read from chrome.storage.local, where the browser's mirror writes them);
//   - it hides what the cookie list names and nothing else. The selectors are read from chrome.storage.local, from the keyed copy of the list that the service
//     worker writes (its "hiding index": service_worker.js has the layout): the keys of this host's domain chain in one read, and, as the page gets its ids and
//     classes, the keys of those tokens, one read for each look. Loading a page therefore does not start the service worker or keep it awake. When there is no
//     usable index (a first start, an update that is writing it, a format this script does not know) the script asks the worker once, with the message below, as
//     it always did, and the worker answers from the list itself and repairs the index. A read of the tokens that finds the index gone or of another version
//     asks the worker for that look alone. Whatever a read returns is a whole list of selectors written by one version of the index, so a page that reads
//     during an update can only hide what one of the two versions names, and no read waits for another. The exceptions of every domain are in 64 small tables (ch:x:<n>), one key each, and the ones of this host's chain are
//     read, and checked, with the index, so generic selectors are never applied without the exceptions of the host; a value of this page's own keys that is not an
//     array of strings is damage, which is not used (the page asks the worker, which sees that the index is put right);
//   - for 10 seconds after the document is done it looks again when the page changes. If one of those selectors matches an element whose computed `display`
//     is `none` (one we hid) and that it has not seen before (a new banner), and `html` or `body` has computed `overflow: hidden` or `position: fixed` in that
//     same look, it sets inline `overflow: auto !important` and `position: static !important`, and restores the scroll position from a negative `top`.
//     That happens once for a banner: a lock that a page sets later (a dialog of its own opening while the banner stays hidden) or after the banner is gone is
//     not ours to undo, and a page that locks itself again is not fought.
// It sends nothing anywhere. Only when it has no usable index does it send the service worker, through the browser's own message channel, the page's address and
// the ids and classes the page has (the same words it reads the index with), and nothing else; it reads nothing from the page but its ids, classes and computed
// styles. What it knows about banners is in a WeakSet in this script's own world, not in the page's DOM. The index is in the extension's storage, which the page
// cannot read (the extension has no web-accessible resources); the style sheet this script adds to the page, with the selectors it hides and the `--crescent-hid`
// marker, is in the page's DOM and a page can read it, as it always could. After the first look it reads only what the page changed (the mutation records), not
// the whole document.
(() => {
  'use strict';
  if (window.top !== window || (location.protocol !== 'http:' && location.protocol !== 'https:')) return;

  const WATCH_MS = 10000;      // how long after the document is done it keeps looking
  const TICK_MS = 250;         // at most one look in this time
  const MARKER = '--crescent-hid';
  const MAX_PER_LOOK = 5000;   // elements read in one look: a page that changes by more at once is not read further in that look
  const CHUNK = 400;           // selectors in one combined query
  const known = new Set();     // selectors already in a style sheet
  const valid = [];            // the ones the browser accepts as selectors (a bad one would make a combined query throw)
  const seenTokens = new Set();
  const hid = new WeakSet();   // banners already seen hidden: once for each
  let pending = {full: false, added: new Set(), changed: new Set()};
  let deadline = Infinity;
  let timer = 0;
  let observer = null;
  let fragment = null;

  let on = false;              // blocking of cookie banners is on for this page

  // The keys of the hiding index (service_worker.js writes them) and of the browser's mirror of its switches. FORMAT is the index format this script reads.
  const STATE_KEY = 'crescentBlocking';
  const FORMAT = 'ch3';
  const INDEX_KEY = 'ch:i';
  const GENERIC_KEY = 'ch:g';
  const EXCEPTIONS_PREFIX = 'ch:x:';
  const SITE_PREFIX = 'ch:s:';
  const TOKEN_PREFIX = 'ch:t:';
  const HOST = /^[a-z0-9_-]+(\.[a-z0-9_-]+)*$/;   // the worker's rules for the list of sites, so that both read the mirror alike
  const MAX_SITES = 500;
  const MAX_TOKENS = 5000;      // the most tokens one look asks about, and the longest one (the worker's limits)
  const MAX_TOKEN_LENGTH = 120;

  // What this page reads the index for: its version, and whether generic selectors apply to this host. null = ask the service worker.
  let indexed = null;

  const list = value => (Array.isArray(value) ? value : []);

  function ask(message) {
    return new Promise(resolve => {
      try {
        chrome.runtime.sendMessage(message, reply => {
          void chrome.runtime.lastError;
          resolve(reply && reply.on === true && Array.isArray(reply.selectors) ? reply : {on: false, selectors: []});
        });
      } catch (error) {
        resolve({on: false, selectors: []});
      }
    });
  }

  // chrome.storage.local.get, or null when it cannot be read (the extension was reloaded under the page, say).
  function read(keys) {
    return new Promise(resolve => {
      try {
        Promise.resolve(chrome.storage.local.get(keys)).then(found => resolve(found && typeof found === 'object' ? found : null), () => resolve(null));
      } catch (error) {
        resolve(null);
      }
    });
  }

  const hostOf = () => String(location.hostname || '').toLowerCase();

  function domainChain(host) {
    const parts = host.split('.');
    const chain = [];
    for (let i = 0; i < parts.length; i++) chain.push(parts.slice(i).join('.'));
    return chain;
  }

  // Is blocking of cookie banners off for this host? The worker's rule: the switch is off, or the host or one above it is in the list of sites.
  function blockingOff(raw, host) {
    const state = raw && typeof raw === 'object' ? raw : {};
    if (state.cookieBanners === false) return true;
    const sites = list(state.sitesOff).filter(site => typeof site === 'string' && HOST.test(site));
    const chain = domainChain(host);
    const narrow = Array.isArray(state.narrowSites) ? state.narrowSites : sites;   // sites that cover no host under them (gov.uk, when www.gov.uk is off); all, in an older browser's state
    return [...new Set(sites)].sort().slice(0, MAX_SITES).some(site => (narrow.includes(site) ? host === site || host === 'www.' + site : chain.includes(site)));
  }

  function usableIndex(index) {
    return Boolean(index) && typeof index === 'object' && index.format === FORMAT && typeof index.version === 'string' && index.version !== '';
  }

  // A list of selectors as the worker writes it: an array of strings, nothing else.
  const selectorList = value => Array.isArray(value) && value.every(selector => typeof selector === 'string');

  function usableGeneric(value) {
    return Boolean(value) && typeof value === 'object' && selectorList(value.a) && selectorList(value.h) && selectorList(value.n);
  }

  // The key of the table a domain's exceptions are in (the worker's rule: service_worker.js, exceptionsKey). A page reads only the tables of its own chain: the whole of it, read by
  // every page, cost each page's process about 0.8 MiB.
  function exceptionsKey(domain) {
    let hash = 0;
    for (let i = 0; i < domain.length; i++) hash = (hash * 31 + domain.charCodeAt(i)) >>> 0;
    return EXCEPTIONS_PREFIX + hash % 64;
  }

  function usableExceptions(value) {
    return Boolean(value) && typeof value === 'object' && Array.isArray(value.l) && Boolean(value.d) && typeof value.d === 'object' && !Array.isArray(value.d);
  }

  const has = (object, key) => Object.prototype.hasOwnProperty.call(object, key);

  // The answer for this page from the index, in the shape of the worker's: {on, selectors}. null = there is no usable index, or a key this page reads is not what the worker writes
  // (ask the worker, which answers from the list and sees that the index is right). Sets `indexed`.
  async function fromIndex() {
    const host = hostOf();
    const chain = domainChain(host);
    const got = await read([STATE_KEY, INDEX_KEY, GENERIC_KEY, ...new Set(chain.map(exceptionsKey)), ...chain.map(domain => SITE_PREFIX + domain)]);
    if (!got) return null;
    if (blockingOff(got[STATE_KEY], host)) return {on: false, selectors: []};
    const generic = got[GENERIC_KEY];
    if (!usableIndex(got[INDEX_KEY]) || !usableGeneric(generic)) return null;
    // the exceptions of the chain come from the tables that were read with the index, so the generic selectors never apply without them
    const excluded = new Set();
    for (const domain of chain) {
      const table = got[exceptionsKey(domain)];
      if (!usableExceptions(table)) return null;      // every table is written, an empty one too: one that is missing is damage
      if (!has(table.d, domain)) continue;
      // the worker's rule for ch:x, for the domains read here: an integer that is an index into the lists, and a list of strings there
      const at = table.d[domain];
      if (!Number.isInteger(at) || at < 0 || at >= table.l.length || !selectorList(table.l[at])) return null;
      const exceptions = table.l[at];
      for (const selector of exceptions) excluded.add(selector);
    }
    const entries = [];
    for (const domain of chain) {
      const entry = got[SITE_PREFIX + domain];
      if (entry === undefined) continue;
      if (!entry || typeof entry !== 'object' || !selectorList(entry.s)) return null;     // damage: not used
      entries.push(entry);
    }
    if (chain.some(domain => generic.h.includes(domain))) {
      indexed = {version: got[INDEX_KEY].version, tokens: false, excluded};
      return {on: true, selectors: []};
    }
    const withTokens = !chain.some(domain => generic.n.includes(domain));
    const found = withTokens ? [...generic.a] : [];
    for (const entry of entries) found.push(...entry.s);
    indexed = {version: got[INDEX_KEY].version, tokens: withTokens, excluded};
    return {on: true, selectors: [...new Set(found)].filter(selector => !excluded.has(selector))};
  }

  // The generic selectors for these tokens, from the index (null = ask the worker for this look: the index is gone, is not the version this page started with, or a key is damaged).
  async function tokensFromIndex(tokens) {
    if (!indexed.tokens) return [];
    const got = await read([STATE_KEY, INDEX_KEY, ...tokens.map(token => TOKEN_PREFIX + token)]);
    if (!got) return null;
    if (blockingOff(got[STATE_KEY], hostOf())) return [];
    if (!usableIndex(got[INDEX_KEY]) || got[INDEX_KEY].version !== indexed.version) return null;
    const found = [];
    for (const token of tokens) {
      const value = got[TOKEN_PREFIX + token];
      if (value === undefined) continue;
      if (!selectorList(value)) return null;
      found.push(...value);
    }
    return [...new Set(found)].filter(selector => !indexed.excluded.has(selector));
  }

  async function pageSelectors() {
    try {
      const reply = await fromIndex();
      if (reply) return reply;
    } catch (error) { /* ask the worker */ }
    indexed = null;
    return ask({t: 'page'});
  }

  async function tokenSelectors(tokens) {
    const names = tokens.filter(token => typeof token === 'string' && token.length < MAX_TOKEN_LENGTH).slice(0, MAX_TOKENS);
    if (indexed) {
      try {
        const found = await tokensFromIndex(names);
        if (found) return found;
      } catch (error) { /* ask the worker */ }
    }
    return (await ask({t: 'tokens', tokens: names})).selectors;
  }

  function accepted(selector) {
    try {
      if (!fragment) fragment = document.createDocumentFragment();
      fragment.querySelector(selector);
      return true;
    } catch (error) {
      return false;
    }
  }

  // One rule per selector: a selector the browser rejects drops only itself, not the rules next to it. Returns the selectors that are new and acceptable.
  function insert(selectors) {
    const fresh = selectors.filter(selector => typeof selector === 'string' && !known.has(selector));
    if (!fresh.length) return [];
    for (const selector of fresh) known.add(selector);
    const style = document.createElement('style');
    style.textContent = fresh.map(selector => `${selector}{display:none !important;${MARKER}:1}`).join('\n');
    (document.documentElement || document).appendChild(style);
    const usable = fresh.filter(accepted);
    valid.push(...usable);
    return usable;
  }

  function combined(list) {
    const queries = [];
    for (let i = 0; i < list.length; i += CHUNK) queries.push(list.slice(i, i + CHUNK).join(','));
    return queries;
  }

  // The elements under `root` that one of `list` matches.
  function matching(root, list) {
    const found = [];
    for (const query of combined(list)) {
      try { for (const element of root.querySelectorAll(query)) found.push(element); } catch (error) { /* a selector the engine turned down late */ }
    }
    return found;
  }

  function matchesAny(element, list) {
    for (const query of combined(list)) {
      try { if (element.matches(query)) return true; } catch (error) { /* as above */ }
    }
    return false;
  }

  // The new tokens (ids as "#id", classes as ".class") of these elements.
  function tokensOf(elements) {
    const fresh = [];
    for (const element of elements) {
      if (element.id && typeof element.id === 'string') {
        const token = '#' + element.id;
        if (!seenTokens.has(token)) { seenTokens.add(token); fresh.push(token); }
      }
      if (element.classList) {
        for (const name of element.classList) {
          const token = '.' + name;
          if (!seenTokens.has(token)) { seenTokens.add(token); fresh.push(token); }
        }
      }
    }
    return fresh;
  }

  // The elements to read tokens from: the whole document the first time, afterwards what changed.
  function scopeOf(work) {
    const scope = [];
    if (work.full) {
      for (const element of document.querySelectorAll('[id],[class]')) { if (scope.length >= MAX_PER_LOOK) break; scope.push(element); }
      return scope;
    }
    for (const element of work.changed) { if (scope.length >= MAX_PER_LOOK) break; scope.push(element); }
    for (const element of work.added) {
      if (scope.length >= MAX_PER_LOOK) break;
      scope.push(element);
      for (const inner of element.querySelectorAll('[id],[class]')) { if (scope.length >= MAX_PER_LOOK) break; scope.push(inner); }
    }
    return scope;
  }

  // Is one of these a banner we have not seen before, hidden by our rule? (display none, and our marker: a page's own display:none is not ours.)
  function newBanner(candidates) {
    let found = false;
    for (const element of candidates) {
      if (hid.has(element) || !element.isConnected) continue;
      const style = getComputedStyle(element);
      if (style.display === 'none' && style.getPropertyValue(MARKER).trim() === '1') {
        hid.add(element);
        found = true;
      }
    }
    return found;
  }

  function undoScrollLock() {
    for (const element of [document.documentElement, document.body]) {
      if (!element) continue;
      const style = getComputedStyle(element);
      const locked = style.overflow === 'hidden' || style.overflowY === 'hidden' || style.position === 'fixed';
      if (!locked) continue;
      const top = style.position === 'fixed' ? parseFloat(element.style.top || style.top) : 0;
      element.style.setProperty('overflow', 'auto', 'important');
      if (style.position === 'fixed') {
        element.style.setProperty('position', 'static', 'important');
        if (top < 0) window.scrollTo(0, -top);
      }
    }
  }

  function stop() {
    if (observer) observer.disconnect();
    observer = null;
    pending = {full: false, added: new Set(), changed: new Set()};
  }

  async function look() {
    timer = 0;
    if (!on) return;
    const work = pending;
    pending = {full: false, added: new Set(), changed: new Set()};
    const tokens = tokensOf(scopeOf(work));
    let fresh = [];
    if (tokens.length) fresh = insert(await tokenSelectors(tokens));
    // New banners: what the new selectors match anywhere, and what the changed parts of the page match. The first look reads everything the selectors match.
    const candidates = [];
    if (work.full) {
      candidates.push(...matching(document, valid));
    } else {
      if (fresh.length) candidates.push(...matching(document, fresh));
      let read = 0;
      for (const element of work.changed) { if (read++ >= MAX_PER_LOOK) break; if (matchesAny(element, valid)) candidates.push(element); }
      for (const element of work.added) {
        if (read++ >= MAX_PER_LOOK) break;
        if (matchesAny(element, valid)) candidates.push(element);
        candidates.push(...matching(element, valid));
      }
    }
    if (newBanner(candidates)) undoScrollLock();
    if (Date.now() >= deadline) stop();
  }

  function lookSoon() {
    if (!timer && Date.now() < deadline + TICK_MS) timer = setTimeout(look, TICK_MS);
  }

  function onMutations(records) {
    for (const record of records) {
      if (record.type === 'childList') {
        for (const node of record.addedNodes) {
          if (node.nodeType === 1 && pending.added.size < MAX_PER_LOOK) pending.added.add(node);
        }
      } else if (record.type === 'attributes' && record.target && record.target.nodeType === 1 && pending.changed.size < MAX_PER_LOOK) {
        pending.changed.add(record.target);
      }
    }
    lookSoon();
  }

  function documentDone() {
    if (!on) return;
    deadline = Date.now() + WATCH_MS;
    pending.full = true;
    look();
    observer = new MutationObserver(onMutations);
    // ids and classes are what a banner gets and what the generic selectors go by; the page's inline styles are not watched
    observer.observe(document.documentElement, {childList: true, subtree: true, attributes: true, attributeFilter: ['id', 'class']});
    setTimeout(stop, WATCH_MS + TICK_MS);
  }

  // Read first (the answer is "off" while blocking is off for this page, and then the script does nothing more), look when the document is done.
  const answered = pageSelectors().then(reply => {
    on = reply.on;
    if (on) insert(reply.selectors);
  });
  const done = () => answered.then(documentDone);
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', done, {once: true});
  else done();
})();
