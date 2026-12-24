// Copyright 2026 Crescent Authors. MIT License.
'use strict';

const $ = id => document.getElementById(id);

function openPracticeChapter() {
  if (['#tabs', '#find', '#split', '#live'].includes(location.hash)) {
    location.replace('practice' + location.hash);
  }
}

openPracticeChapter();
window.addEventListener('hashchange', openPracticeChapter);

// These two demonstrations affect only elements in this page.
const spaceButton = $('switch-space');
const pinButton = $('sample-pin');
let design = false;
let pinned = false;
spaceButton.hidden = false;
pinButton.hidden = false;
spaceButton.addEventListener('click', () => {
  design = !design;
  $('space-sample').classList.toggle('design', design);
  $('sample-icon').textContent = design ? '◈' : '◌';
  $('sample-space').textContent = design ? 'Design' : 'Personal';
  $('sample-page').textContent = design ? 'Project notes' : 'Weekend reading';
  spaceButton.textContent = design ? 'Switch the sample to Personal' : 'Switch the sample to Design';
});
pinButton.addEventListener('click', () => {
  pinned = !pinned;
  $('pin-sample').classList.toggle('pinned', pinned);
  $('pin-state').textContent = pinned ? 'Pinned in Design' : 'Today';
  pinButton.textContent = pinned ? 'Unpin the sample page' : 'Pin the sample page';
});

// Use the actual shortcuts from this browser, including user overrides.
const keycaps = document.querySelectorAll('[data-key]');
if (!navigator.platform.startsWith('Mac')) {
  for (const cap of keycaps) cap.textContent = cap.textContent.replace('⌘ ', 'Ctrl+');
}

const hubStatus = {
  host: 'This computer hosts your Hub.',
  client: 'This computer syncs through your existing Hub.',
  local: 'To connect another device, open Settings and set up a Hub for your Crescent Browser account.',
};

if (window.chrome?.send) {
  window.cr = window.cr || {};
  window.cr.webUIResponse = (id, ok, state) => {
    if (id !== 'welcome-guide' || !ok) return;
    for (const cap of keycaps) {
      cap.textContent = state.keys?.[cap.dataset.key] || 'Unassigned';
    }
    $('hub-status').textContent = hubStatus[state.hub] || hubStatus.local;
    if (state.syncAvailable === false) {
      $('hub-status').textContent = 'Sync is not on Windows yet. Your Spaces, folders and pins stay on this computer.';
      $('sync-how').hidden = true;
    }
  };
  chrome.send('getGuide', ['welcome-guide']);
} else {
  $('hub-status').textContent = hubStatus.local;
}
