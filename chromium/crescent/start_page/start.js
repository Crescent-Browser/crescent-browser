// Copyright 2026 Crescent Authors. MIT License.
// chrome://crescent-start: the empty page. It paints the Space's colours and
// shows nothing else, ever. Typing or pasting on it still goes into the
// command bar for this tab, as it does on any empty page.
'use strict';
(() => {
  // --- chrome.send bridge (WebUIMessageHandler callbacks) ---
  const pending = new Map();
  let nextId = 0;
  window.cr = window.cr || {};
  window.cr.webUIResponse = (id, ok, value) => {
    const callback = pending.get(id);
    if (!callback) return;
    pending.delete(id);
    ok ? callback.resolve(value) : callback.reject(value);
  };
  const listeners = new Map();
  window.cr.webUIListenerCallback = (event, ...args) => listeners.get(event)?.(...args);
  function request(message, ...args) {
    if (!window.chrome || !chrome.send) return Promise.reject(new Error('Not running as chrome://crescent-start'));
    const id = `start-${nextId++}`;
    return new Promise((resolve, reject) => {
      pending.set(id, {resolve, reject});
      chrome.send(message, [id, ...args]);
    });
  }

  const root = document.documentElement;
  function show(info) {
    if (!info) return;
    const colors = (info.look && info.look.colors) || {};
    for (const name of ['top', 'bottom']) {
      if (typeof colors[name] === 'string') root.style.setProperty(`--${name}`, colors[name]);
    }
    root.style.colorScheme = info.look && info.look.dark ? 'dark' : 'light';
  }

  // `pasted` text isn't completed inline, as the address bar never
  // completes a paste.
  function openBar(text, pasted = false) {
    if (window.chrome && chrome.send) chrome.send('openBar', [text, pasted]);
  }

  // Option makes characters on a Mac; elsewhere Alt runs menu accelerators.
  // AltGr (Ctrl and Alt together on Windows) makes characters everywhere.
  const mac = /Mac/.test(navigator.platform);
  document.addEventListener('keydown', (event) => {
    if (event.defaultPrevented || event.isComposing) return;
    const altGraph = event.getModifierState && event.getModifierState('AltGraph');
    if (event.metaKey || (event.ctrlKey && !altGraph) || (event.altKey && !mac && !altGraph)) return;
    // An input method or an accent key: open the bar empty, so the rest of
    // the composition happens in its field.
    if (event.key === 'Process' || event.key === 'Dead') {
      openBar('');
      return;
    }
    if (event.key === 'Enter' || event.key === ' ') {
      event.preventDefault();
      openBar('');
      return;
    }
    // One character (Option combinations included): it starts the query.
    if ([...event.key].length === 1) {
      event.preventDefault();
      openBar(event.key);
    }
  });

  // ⌘V with nothing to paste into: the text goes into the bar.
  document.addEventListener('paste', (event) => {
    const text = event.clipboardData ? event.clipboardData.getData('text/plain') : '';
    if (!text.trim()) return;
    event.preventDefault();
    // The browser keeps 2,048 characters; don't send a huge clipboard whole,
    // and don't cut a character in two.
    let cut = text.slice(0, 8192);
    if (/[\uD800-\uDBFF]$/.test(cut)) cut = cut.slice(0, -1);
    openBar(cut, true);
  });

  listeners.set('start-page-changed', show);
  request('startPageReady').then(show, () => {});
})();
