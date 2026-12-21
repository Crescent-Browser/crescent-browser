// Copyright 2026 Crescent Authors. MIT License.
// Crescent's theme variables on one of its own pages (crescent/theme_vars_handler.h). The browser sends the look of the page's Space as `--crescent-*`
// variables when the page asks and again each time the look changes; this sets each on :root, so no page reloads to change colour. theme.css, linked in the
// page's <head>, has the same variables with fixed values, the same for every Profile and Space, so the first paint has something to draw with and nothing of
// a person's look is in a file any page can load. One shared file, embedded with each page's own.
//
// The page's own script may be loaded before or after this one: the callback the browser calls for an event is wrapped, whoever sets it, and every other event
// goes on to the page's own.
'use strict';
(() => {
  const EVENT = 'crescent-theme-changed';
  const READY = 'crescentThemeReady';
  // The shape of a name, not a list of them: the names are native/core/config/theme_css_names.lock's (a test holds every name in it to this shape), so a name
  // added there, such as --crescent-bar-line-1, needs no change here.
  const NAME = /^--crescent-[a-z][a-z0-9]*(-[a-z0-9]+)*$/;
  const root = document.documentElement;
  let applied = new Set();

  function apply(info) {
    if (!info || typeof info.variables !== 'object' || info.variables === null) return;
    const now = new Set();
    for (const [name, value] of Object.entries(info.variables)) {
      if (!NAME.test(name) || typeof value !== 'string') continue;
      root.style.setProperty(name, value);
      now.add(name);
    }
    // A variable the browser no longer sends goes back to the stylesheet's.
    for (const name of applied) if (!now.has(name)) root.style.removeProperty(name);
    applied = now;
    // One scheme for the colours and for what the browser draws in them (scroll bars, form controls, the canvas): the one the variables are of.
    if (info.scheme === 'dark' || info.scheme === 'light') {
      root.setAttribute('data-crescent-scheme', info.scheme);
      root.style.colorScheme = info.scheme;
    }
    document.dispatchEvent(new CustomEvent(EVENT, {detail: info}));
  }

  const cr = (window.cr = window.cr || {});
  let inner = cr.webUIListenerCallback;
  function listener(event, ...args) {
    if (event === EVENT) apply(args[0]);
    return typeof inner === 'function' ? inner(event, ...args) : undefined;
  }
  Object.defineProperty(cr, 'webUIListenerCallback', {
    configurable: true,
    enumerable: true,
    get: () => listener,
    set: (callback) => { inner = callback; },
  });

  if (window.chrome && chrome.send) chrome.send(READY, []);
})();
