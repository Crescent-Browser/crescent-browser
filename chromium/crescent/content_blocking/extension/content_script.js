// Copyright 2026 Crescent Authors. MIT License.
// Crescent Blocking: the content script. It hides cookie banners (never answers them) and undoes the scroll lock a banner it hid leaves behind.
//
// Written from the rules of docs/plans/content-blocking-desktop.md, D3:
//   - main frame only, from document start; it acts only while the browser says blocking is on for this page (the service worker answers with the
//     selectors that apply, or with none);
//   - it hides what the cookie list names and nothing else. The selectors come from the service worker: the ones for this host, and, as the page gets its
//     ids and classes, the generic ones that go with them (one selector in a hundred has none and is always sent);
//   - for 10 seconds after the document is done it looks again when the page changes. If one of those selectors matches an element whose computed `display`
//     is `none` (one we hid) and that it has not seen before (a new banner), and `html` or `body` has computed `overflow: hidden` or `position: fixed` in that
//     same look, it sets inline `overflow: auto !important` and `position: static !important`, and restores the scroll position from a negative `top`.
//     That happens once for a banner: a lock that a page sets later (a dialog of its own opening while the banner stays hidden) or after the banner is gone is
//     not ours to undo, and a page that locks itself again is not fought.
// It sends the service worker the page's address through the browser's own message channel and never anything else, and it reads nothing from the page
// but its ids, classes and computed styles. What it knows about banners is in a WeakSet in this script's own world, not in the page's DOM. After the first look
// it reads only what the page changed (the mutation records), not the whole document.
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

  let on = false;              // the service worker says blocking of cookie banners is on for this page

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
    if (tokens.length) fresh = insert((await ask({t: 'tokens', tokens})).selectors);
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

  // Ask first (the answer is "off" while blocking is off for this page, and then the script does nothing more), look when the document is done.
  const answered = ask({t: 'page'}).then(reply => {
    on = reply.on;
    if (on) insert(reply.selectors);
  });
  const done = () => answered.then(documentDone);
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', done, {once: true});
  else done();
})();
