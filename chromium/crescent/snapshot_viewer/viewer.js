// Copyright 2026 Crescent Authors. MIT License.
// chrome://crescent-snapshot-viewer/<id>: asks the browser what the snapshot is (crescent/snapshot_ui.cc), then shows the bar and frames the copy, or
// says why it can't be shown. The copy itself runs no script and loads nothing; its links open in new tabs.
'use strict';
(() => {
  const pending = new Map();
  let nextId = 0;
  window.cr = window.cr || {};
  window.cr.webUIResponse = (id, ok, value) => {
    const callback = pending.get(id);
    if (!callback) return;
    pending.delete(id);
    ok ? callback.resolve(value) : callback.reject(value);
  };
  window.cr.webUIListenerCallback = () => {};
  function request(message, ...args) {
    if (!window.chrome || !chrome.send) return Promise.reject(new Error('Not running as chrome://crescent-snapshot-viewer'));
    const id = `snapshot-${nextId++}`;
    return new Promise((resolve, reject) => {
      pending.set(id, {resolve, reject});
      chrome.send(message, [id, ...args]);
    });
  }

  const id = location.pathname.replace(/^\/+/, '');
  const where = document.getElementById('where');
  const live = document.getElementById('live');
  const main = document.getElementById('main');
  const message = document.getElementById('message');
  let source = '';

  const openLive = () => {
    if (window.chrome && chrome.send) chrome.send('openLive', [id]);
  };
  live.addEventListener('click', openLive);
  document.getElementById('message-live').addEventListener('click', openLive);

  const dateText = (iso) => {
    const date = new Date(iso);
    if (Number.isNaN(date.getTime())) return '';
    return date.toLocaleDateString(undefined, {year: 'numeric', month: 'short', day: 'numeric'});
  };

  function say(title, text, canOpen) {
    document.getElementById('message-title').textContent = title;
    document.getElementById('message-text').textContent = text;
    document.getElementById('message-live').hidden = !canOpen;
    message.hidden = false;
  }

  request('info', id).then((info) => {
    source = info.source || '';
    live.hidden = !source;
    const parts = [];
    if (info.site) parts.push(info.site);
    else if (source) {
      try { parts.push(new URL(source).hostname.replace(/^www\./, '')); } catch (e) { /* not shown */ }
    }
    const date = dateText(info.captured);
    if (date) parts.push(date);
    if (info.mode === 'reader') parts.push('Reader');
    where.textContent = parts.length ? ' · ' + parts.join(' · ') : '';
    document.title = info.title || 'Snapshot';
    if (info.state === 'missing') {
      say("This snapshot isn't on this computer any more.", 'It was deleted, or it was taken on another device and hasn\'t arrived yet.', !!source);
      return;
    }
    if (info.state === 'newer') {
      say('This snapshot needs a newer Crescent.', 'It was saved by a newer version. Update Crescent to read it.', !!source);
      return;
    }
    if (info.state !== 'ok') {
      say("This snapshot can't be shown.", 'Its file is damaged.', !!source);
      return;
    }
    const frame = document.createElement('iframe');
    // Its own opaque origin, no script, no forms, no navigating this page; links (target=_blank) open as ordinary tabs.
    frame.setAttribute('sandbox', 'allow-popups allow-popups-to-escape-sandbox');
    frame.title = info.title || 'Snapshot';
    frame.src = info.frame;
    main.appendChild(frame);
  }).catch(() => say("This snapshot can't be shown.", '', false));
})();
