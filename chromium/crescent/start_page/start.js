// Copyright 2026 Crescent Authors. MIT License.
// chrome://crescent-start: the empty page. It paints the Space's colours and
// shows nothing else, ever. Typing or pasting on it still goes into the
// command bar for this tab, as it does on any empty page.
'use strict';
(() => {
  // The colours and the light or dark of the page are the theme variables (theme_vars.js, crescent/theme_vars_handler.h): --crescent-page-top, --crescent-page-bottom
  // and the colour scheme, all from the one message of the browser. This script sets none of them.

  // `pasted` text isn't completed inline, as the address bar never
  // completes a paste.
  function openBar(text, pasted = false) {
    if (window.chrome && chrome.send) chrome.send('openBar', [text, pasted]);
  }

  // On a page of yours (crescent/pages_ui.cc) Space scrolls and Enter follows the link that has the focus, so only characters and a paste go to the bar; what is typed
  // into a field stays in it.
  const page = document.querySelector('main') !== null;
  const editing = (target) => !!(target && target.closest && target.closest('input,textarea,select,[contenteditable]'));

  // Option makes characters on a Mac; elsewhere Alt runs menu accelerators.
  // AltGr (Ctrl and Alt together on Windows) makes characters everywhere.
  const mac = /Mac/.test(navigator.platform);
  document.addEventListener('keydown', (event) => {
    if (event.defaultPrevented || event.isComposing || editing(event.target)) return;
    const altGraph = event.getModifierState && event.getModifierState('AltGraph');
    if (event.metaKey || (event.ctrlKey && !altGraph) || (event.altKey && !mac && !altGraph)) return;
    // An input method or an accent key: open the bar empty, so the rest of
    // the composition happens in its field.
    if (event.key === 'Process' || event.key === 'Dead') {
      openBar('');
      return;
    }
    if (event.key === 'Enter' || event.key === ' ') {
      if (page) return;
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
    if (editing(event.target)) return;
    const text = event.clipboardData ? event.clipboardData.getData('text/plain') : '';
    if (!text.trim()) return;
    event.preventDefault();
    // The browser keeps 2,048 characters; don't send a huge clipboard whole,
    // and don't cut a character in two.
    let cut = text.slice(0, 8192);
    if (/[\uD800-\uDBFF]$/.test(cut)) cut = cut.slice(0, -1);
    openBar(cut, true);
  });

})();
