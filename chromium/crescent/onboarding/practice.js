// Copyright 2026 Crescent Authors. MIT License.
// Practice room (chrome://crescent-welcome/practice): three chapters with a
// practice window, and a fourth that follows the person's own sidebar. The
// practice sidebar is a model in this page; nothing there touches the
// person's own tabs, pins or Spaces, and the fourth chapter only reads them.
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
  window.cr.webUIListenerCallback = () => {};
  function request(message, ...args) {
    if (!window.chrome || !chrome.send) return Promise.reject(new Error('Not running as chrome://crescent-welcome'));
    const id = `guide-${nextId++}`;
    return new Promise((resolve, reject) => {
      pending.set(id, {resolve, reject});
      chrome.send(message, [id, ...args]);
    });
  }

  const $ = (id) => document.getElementById(id);
  function el(tag, props = {}, ...children) {
    const node = document.createElement(tag);
    for (const [key, value] of Object.entries(props)) {
      if (key === 'class') node.className = value;
      else if (key === 'text') node.textContent = value;
      else if (key === 'style') { if (value) node.style.cssText = value; }
      else if (key.startsWith('on')) node.addEventListener(key.slice(2), value);
      else if (value !== undefined && value !== null && value !== false) node.setAttribute(key, value === true ? '' : value);
    }
    for (const child of children.flat()) if (child) node.append(child);
    return node;
  }
  function announce(text) {
    const live = $('announce');
    live.textContent = '';
    requestAnimationFrame(() => { live.textContent = text; });
  }

  // What the browser tells the page: current key bindings and settings.
  const server = {keys: {}, archiveHours: 12, mode: 'spectrum'};
  const keys = (id) => server.keys[id] || '';
  function keyCap(id, fallback) {
    const text = keys(id) || fallback;
    return text ? el('span', {class: 'kbd', text}) : null;
  }

  // --- The practice model -----------------------------------------------------
  const TABS = {
    mail: {name: 'Mail', letter: 'M', color: '#d9534f'},
    calendar: {name: 'Calendar', letter: 'C', color: '#3d7be0'},
    trip: {name: 'Weekend trip', letter: 'W', color: '#2f9e6e'},
    recipe: {name: 'Pasta recipe', letter: 'P', color: '#d98a2b'},
    news: {name: 'Morning news', letter: 'N', color: '#6c5ce7'},
    notes: {name: 'Notes', letter: 'N', color: '#c4a23a'},
    itinerary: {name: 'Itinerary', letter: 'I', color: '#1f8fa6'},
  };
  let model;
  function reset() {
    model = {
      favorites: ['calendar'],
      pinned: [{type: 'tab', id: 'notes'}],
      today: ['mail', 'trip', 'recipe', 'news'],
      archived: 0,
      active: 'mail',
      just: null,
      split: false, focus: 0,
      peek: false,
    };
  }
  reset();
  const name = (id) => TABS[id] ? TABS[id].name : id;
  function removeEverywhere(id) {
    model.favorites = model.favorites.filter((t) => t !== id);
    model.today = model.today.filter((t) => t !== id);
    const strip = (entries) => entries.filter((e) => !(e.type === 'tab' && e.id === id))
        .map((e) => e.type === 'folder' ? {...e, children: strip(e.children)} : e);
    model.pinned = strip(model.pinned);
  }
  function findFolder(entries, folderName) {
    for (const entry of entries) {
      if (entry.type !== 'folder') continue;
      if (entry.name === folderName) return entry;
      const inner = findFolder(entry.children, folderName);
      if (inner) return inner;
    }
    return null;
  }
  const isPinned = (entries, id) => entries.some((e) => (e.type === 'tab' && e.id === id) ||
                                               (e.type === 'folder' && isPinned(e.children, id)));

  const practice = {
    favorite(id) {
      if (model.favorites.includes(id)) return `${name(id)} is already a Favorite.`;
      removeEverywhere(id);
      model.favorites.push(id);
      model.just = id;
      return `${name(id)} is now a Favorite, at the top of every Space.`;
    },
    pin(id) {
      if (isPinned(model.pinned, id)) return `${name(id)} is already pinned.`;
      removeEverywhere(id);
      model.pinned.push({type: 'tab', id});
      model.just = id;
      return `${name(id)} is pinned above the line.`;
    },
    addFolder() {
      if (findFolder(model.pinned, 'Weekends')) return 'Weekends is already there.';
      const children = [];
      if (isPinned(model.pinned, 'trip')) {
        model.pinned = model.pinned.filter((e) => !(e.type === 'tab' && e.id === 'trip'));
        children.push({type: 'tab', id: 'trip'});
      }
      model.pinned.push({type: 'folder', name: 'Weekends', children});
      model.just = 'folder:Weekends';
      return children.length ? 'Weekends holds Weekend trip now.' : 'A Weekends folder is above the line.';
    },
    nestFolder() {
      const outer = findFolder(model.pinned, 'Weekends');
      if (!outer) return 'Add the Weekends folder first.';
      if (findFolder(outer.children, 'Ideas')) return 'Ideas is already inside Weekends.';
      outer.children.push({type: 'folder', name: 'Ideas', children: []});
      model.just = 'folder:Ideas';
      return 'Ideas sits inside Weekends.';
    },
    clearToday() {
      const count = model.today.length;
      if (!count) return 'There are no Today tabs to clear.';
      model.archived += count;
      // Crescent shows a remaining tab: a pin first, else a Favorite.
      if (model.today.includes(model.active)) model.active = flatPinned(model.pinned)[0] || model.favorites[0] || null;
      model.today = [];
      model.just = 'archive';
      return `${count} Today ${count === 1 ? 'tab moved' : 'tabs moved'} to Archive. Favorites and pins stayed.`;
    },
    // Crescent puts a kept Peek beside its source tab, or at the top of
    // Today when the source is pinned.
    openPeek() {
      model.peek = false;
      const at = model.today.indexOf('trip');
      if (!model.today.includes('itinerary')) model.today.splice(at < 0 ? 0 : at + 1, 0, 'itinerary');
      model.active = 'itinerary';
      model.just = 'itinerary';
      return at < 0 ? 'The Peek is a Today tab now, at the top of Today, since Weekend trip is pinned.'
                    : 'The Peek is a Today tab now, beside the page it came from.';
    },
    open(id) {
      if (!TABS[id]) return '';
      if (!model.favorites.includes(id) && !isPinned(model.pinned, id) && !model.today.includes(id)) model.today.unshift(id);
      model.active = id;
      model.just = id;
      return `Switched to ${name(id)}.`;
    },
  };
  function act(action, ...args) {
    const message = practice[action](...args);
    render(action === 'openPeek' ? 'tab-itinerary' : undefined);
    if (message) {
      announce(message);
      const result = $('result');
      if (result) result.textContent = message;
    }
  }

  // --- The practice sidebar ----------------------------------------------------
  function tabIcon(id) {
    return el('span', {class: 'icon', style: `background:${TABS[id].color}`, 'aria-hidden': 'true', text: TABS[id].letter});
  }
  function tabRow(id, depth, folder) {
    return el('button', {class: `prow${model.just === id ? ' just' : ''}`, type: 'button', 'data-key': `tab-${id}`,
                         style: depth ? `padding-left:${8 + depth * 14}px` : null,
                         'aria-label': folder ? `${name(id)}, in ${folder}` : null,
                         'aria-current': model.active === id ? 'page' : null,
                         onclick: () => act('open', id)},
              tabIcon(id), el('span', {class: 'name', text: name(id)}));
  }
  function pinnedRows(entries, depth, folder) {
    const rows = [];
    for (const entry of entries) {
      if (entry.type === 'tab') {
        rows.push(tabRow(entry.id, depth, folder));
      } else {
        const label = folder ? `Folder ${entry.name}, in ${folder}` : `Folder ${entry.name}`;
        rows.push(el('div', {class: `prow folder${model.just === `folder:${entry.name}` ? ' just' : ''}`,
                             style: depth ? `padding-left:${8 + depth * 14}px` : null, role: 'note',
                             'aria-label': label},
                     el('span', {class: 'icon', 'aria-hidden': 'true', text: '▾'}),
                     el('span', {class: 'name', text: entry.name})));
        rows.push(...pinnedRows(entry.children, depth + 1, entry.name));
      }
    }
    return rows;
  }
  function renderSidebar() {
    const favorites = model.favorites.length
        ? model.favorites.map((id) => el('button', {class: `pfav${model.just === id ? ' just' : ''}`, type: 'button', 'data-key': `fav-${id}`,
                                                    style: `background:${TABS[id].color}`, 'aria-label': `${name(id)} (Favorite)`,
                                                    'aria-current': model.active === id ? 'page' : null,
                                                    onclick: () => act('open', id), text: TABS[id].letter}))
        : [el('div', {class: 'empty', text: 'Favorites go here'})];
    $('sidebar').replaceChildren(
        el('div', {class: 'ps-space'}, el('span', {'aria-hidden': 'true', text: '🚀'}), el('span', {text: 'Personal'})),
        el('div', {class: 'ps-favs', role: 'group', 'aria-label': 'Favorites'}, favorites),
        el('div', {class: 'ps-list', role: 'group', 'aria-label': 'Pinned tabs'}, pinnedRows(model.pinned, 0)),
        el('div', {class: 'ps-line'},
           el('span', {text: 'Today'}),
           el('button', {class: 'clear', type: 'button', 'aria-label': 'Clear Today tabs', 'data-key': 'clear',
                         onclick: () => act('clearToday'), text: 'Clear'})),
        el('div', {class: 'ps-list', role: 'group', 'aria-label': 'Today tabs'}, model.today.map((id) => tabRow(id, 0))),
        el('div', {class: `ps-archive${model.just === 'archive' ? ' just' : ''}`,
                   text: model.archived ? `Archive: ${model.archived} ${model.archived === 1 ? 'tab' : 'tabs'}` : 'Archive: empty'}));
  }

  // --- Chapters -----------------------------------------------------------------
  const archiveText = () => {
    const hours = server.archiveHours;
    if (hours === 0) return 'Crescent Browser keeps them until you clear them (Archive tabs after: Never, in Settings).';
    const span = hours === 168 ? '7 days' : hours === 720 ? '30 days' : `${hours} hours`;
    return `Crescent Browser archives one you haven't used for ${span} (Archive tabs after, in Settings).`;
  };
  const LESSONS = [
    {title: 'Keep everyday apps as Favorites',
     text: () => `Favorites are the icons at the top of the sidebar, the same in every Space. Drag a tab up there${navigator.platform.startsWith('Win') ? '' : ', or choose Tab › Add or Remove Favorite in the menu bar'}.`,
     actions: () => [el('button', {class: 'btn btn-prism cut', type: 'button', 'data-key': 'do-favorite', onclick: () => act('favorite', 'mail'), text: 'Add Mail to Favorites'})]},
    {title: 'Pin what you come back to',
     text: () => 'Pinned tabs stay above the line until you unpin them. Drag a tab above the line to pin it.',
     key: 'pin', keyLabel: 'Pin or unpin the tab you’re on',
     actions: () => [el('button', {class: 'btn btn-prism cut', type: 'button', 'data-key': 'do-pin', onclick: () => act('pin', 'trip'), text: 'Pin Weekend trip'})]},
    {title: 'Group pins in folders',
     text: () => 'Folders hold pinned tabs and other folders. Drop one pin onto another, or choose New Folder from the sidebar’s + menu or the Space’s menu.',
     actions: () => [el('button', {class: 'btn btn-ghost cut', type: 'button', 'data-key': 'do-folder', onclick: () => act('addFolder'), text: 'Add a folder'}),
                     el('button', {class: 'btn btn-ghost cut', type: 'button', 'data-key': 'do-nest', onclick: () => act('nestFolder'), text: 'Nest a folder'})]},
    {title: 'Let Today tabs go',
     text: () => `Tabs below the line are Today tabs. ${archiveText()} Clear on the line archives them all now; Favorites and pins stay.`,
     key: 'clearToday', keyLabel: 'Clear Today',
     actions: () => [el('button', {class: 'btn btn-prism cut', type: 'button', 'data-key': 'do-clear', onclick: () => act('clearToday'), text: 'Clear Today'})]},
  ];
  const CHAPTERS = {
    tabs: {title: 'Tabs and folders',
           intro: 'Favorites sit at the top, pinned tabs stay above the line, and Today tabs below it come and go.'},
    find: {title: 'Find anything',
           intro: 'One bar opens pages, searches the web and finds the tabs you already have.'},
    split: {title: 'Split View and Peek',
            intro: 'Put pages side by side, or glance at a link without leaving the page you’re on.'},
    live: {title: 'In your sidebar',
           intro: 'Now try them for real. This list ticks by itself as your own sidebar changes; nothing here changes it for you.'},
  };
  let chapter = 'tabs';
  let lesson = 0;
  let barQuery = '';
  let barSelected = 0;

  function renderTabsLesson() {
    const item = LESSONS[lesson];
    return [
      el('div', {class: 'lesson-head'}, el('div', {class: 'eyebrow', text: `Try it · ${lesson + 1} of ${LESSONS.length}`})),
      el('h2', {text: item.title, tabindex: '-1', 'data-key': 'lesson-title'}),
      el('p', {text: item.text()}),
      item.key && keys(item.key) ? shortcutList([[item.key, item.keyLabel]]) : null,
      el('div', {class: 'actions'}, item.actions()),
      el('div', {class: 'result', id: 'result', 'aria-hidden': 'true'}),
      el('div', {class: 'steps-nav'},
         el('span', {class: 'count', text: `${lesson + 1} / ${LESSONS.length}`}),
         el('button', {class: 'btn btn-quiet', type: 'button', disabled: lesson === 0,
                       onclick: () => goLesson(-1), text: 'Back'}),
         lesson < LESSONS.length - 1
             ? el('button', {class: 'btn btn-primary cut', type: 'button', onclick: () => goLesson(1), text: 'Next'})
             : el('button', {class: 'btn btn-primary cut', type: 'button', onclick: () => select('find'), text: 'Next chapter'})),
    ];
  }

  function shortcutList(items) {
    return el('ul', {class: 'keys'}, items.filter(([id, , fallback]) => keys(id) || fallback)
        .map(([id, label, fallback]) => el('li', {}, el('span', {text: label}), keyCap(id, fallback))));
  }

  function renderFindLesson() {
    return [
      el('h2', {class: 'eyebrow', text: 'Try it'}),
      el('p', {text: 'Type in the practice bar: part of a tab’s name finds it, anything else becomes a search. Return switches to the highlighted row; Escape clears it.'}),
      el('div', {class: 'result', id: 'result', 'aria-hidden': 'true'}),
      el('h2', {class: 'eyebrow', text: 'In Crescent Browser'}),
      shortcutList([['commandBar', 'Open the command bar'], ['currentURL', 'Edit this page’s address'],
                    ['copyURL', 'Copy this page’s address'], ['switcher', 'Go back to your last tab'],
                    ['toggleSidebar', 'Show or hide the sidebar']]),
      el('div', {class: 'steps-nav'},
         el('button', {class: 'btn btn-quiet', type: 'button', onclick: () => select('tabs', LESSONS.length - 1), text: 'Back'}),
         el('button', {class: 'btn btn-primary cut', type: 'button', onclick: () => select('split'), text: 'Next chapter'})),
    ];
  }

  function renderSplitLesson() {
    return [
      el('h2', {class: 'eyebrow', text: 'Try it'}),
      el('p', {text: 'Split the practice page, then click a pane (or Tab to it and press Return) to work in it.' +
                     (keys('peek') ? ' Shift-click the link on the page (or press Shift-Return on it) to Peek at it.' : '')}),
      el('div', {class: 'actions'},
         el('button', {class: 'btn btn-prism cut', type: 'button', disabled: model.split, 'data-key': 'do-split',
                       onclick: () => { model.split = true; model.focus = 1; render('do-close'); announce('Split right: a new page opened beside this one.'); },
                       text: 'Split right'}),
         el('button', {class: 'btn btn-ghost cut', type: 'button', disabled: !model.split, 'data-key': 'do-close',
                       onclick: () => { model.split = false; model.focus = 0; render('do-split'); announce('The second pane closed.'); },
                       text: 'Close pane'})),
      el('div', {class: 'result', id: 'result', 'aria-hidden': 'true'}),
      el('h2', {class: 'eyebrow', text: 'In Crescent Browser'}),
      shortcutList([['splitRight', 'Split right with a new page'], ['peek', 'Peek at a link'],
                    ['peekTab', 'Keep a Peek as a tab']]),
      el('div', {class: 'steps-nav'},
         el('button', {class: 'btn btn-quiet', type: 'button', onclick: () => select('find'), text: 'Back'}),
         el('button', {class: 'btn btn-primary cut', type: 'button', onclick: () => select('live'), text: 'Next chapter'})),
    ];
  }

  // --- The live chapter: what the person's own sidebar holds ---------------------
  // The browser counts them (getLiveFacts); the list is only read, never acted on.
  const plural = (n, one, many = `${one}s`) => `${n} ${n === 1 ? one : many}`;
  const isMac = /Mac/.test(navigator.platform);
  const LIVE = [
    {id: 'favorite', title: 'Add a Favorite', done: (f) => f.favorites > 0,
     how: () => `Drag a tab to the icons at the top of the sidebar${isMac ? ', or choose Tab › Add or Remove Favorite' : ''}.`,
     status: (f) => plural(f.favorites, 'Favorite')},
    {id: 'pin', title: 'Pin a tab', done: (f) => f.pins > 0,
     how: () => `Drag a tab above the line${keys('pin') ? `, or press ${keys('pin')}` : ''}.`,
     status: (f) => plural(f.pins, 'pinned tab')},
    {id: 'folder', title: 'Put a pin in a folder', done: (f) => f.inFolder > 0, folders: true,
     how: 'Choose New Folder from the sidebar’s + menu, then drag a pin onto it, or choose Move to… in a pinned tab’s menu.',
     status: (f) => `${plural(f.folders, 'folder')}, ${f.inFolder} ${f.inFolder === 1 ? 'pin' : 'pins'} inside`},
    {id: 'nest', title: 'Nest a folder', done: (f) => f.nested > 0, folders: true,
     how: 'Make a second folder, then right-click it, choose Move Folder… and pick the first one.',
     status: (f) => plural(f.nested, 'folder inside another', 'folders inside others')},
    {id: 'split', title: 'Open a split view', done: (f) => f.splitPanes >= 2,
     how: () => `Select a tab below the line (not a pin), then choose New Split from the + menu${keys('splitRight') ? `, or press ${keys('splitRight')} to split right with a new page` : ''}.`,
     status: (f) => f.splitPanes >= 2 ? `${f.splitPanes} tabs in split views` : 'No split view yet'},
    {id: 'space', title: 'Make a second Space', done: (f) => f.spaces >= 2,
     how: 'Choose New Space from the + menu.',
     status: (f) => plural(f.spaces, 'Space')},
  ];
  const live = {facts: null, failed: false, timer: 0, done: new Set()};
  const liveHow = (item) => typeof item.how === 'function' ? item.how() : item.how;
  // Changing a node's text replaces it, which drops a selection inside it and makes a screen
  // reader announce it again: only text that is different is written.
  const setText = (node, text) => { if (node && node.textContent !== text) node.textContent = text; };

  function renderLiveLesson() {
    return [
      el('h2', {class: 'eyebrow', text: 'Try it'}),
      el('p', {id: 'live-note', class: 'live-note', hidden: true}),
      el('p', {id: 'live-summary', text: ''}),
      el('ul', {class: 'checklist', id: 'live-list', 'aria-label': 'Things to try in your sidebar'}),
      el('div', {class: 'steps-nav'},
         el('button', {class: 'btn btn-quiet', type: 'button', onclick: () => select('split'), text: 'Back'}),
         el('button', {class: 'btn btn-primary cut', type: 'button',
                       onclick: () => { reset(); barQuery = ''; select('tabs', 0); }, text: 'Start over'})),
    ];
  }
  function buildLiveList(list) {
    list.replaceChildren(...LIVE.map((item) =>
        el('li', {class: 'check', 'data-id': item.id, 'data-done': 'false'},
           el('span', {class: 'tick', 'aria-hidden': 'true'}),
           el('div', {class: 'check-body'},
              el('div', {class: 'check-title'}, item.title, el('span', {class: 'sr-only', text: ' (not yet)'})),
              el('div', {class: 'check-how'}),
              el('div', {class: 'check-status', hidden: true})))));
  }
  // Updates the list in place: the rows stay mounted, and only what changed is written.
  function updateLive(announceChanges) {
    const list = $('live-list');
    if (!list) return;
    if (list.children.length !== LIVE.length) buildLiveList(list);
    const facts = live.facts;
    const summary = $('live-summary');
    const note = $('live-note');
    // A tick stays for this visit once earned: moving your only pin to the
    // Favorites doesn't take the pin lesson back. The counts underneath stay live.
    const reached = (item) => !!facts && (item.done(facts) || live.done.has(item.id));
    const finished = LIVE.filter(reached);
    if (!facts) {
      setText(summary, live.failed ? 'This page couldn’t read your sidebar. Open it from Crescent Browser to see your progress.'
                                   : 'Looking at your sidebar…');
    } else {
      setText(summary, finished.length === LIVE.length
          ? 'That’s all of them. Open Getting Started again any time from the command bar or Settings.'
          : `${finished.length} of ${LIVE.length} done. Try the next one in your sidebar; this list keeps up as you go.`);
    }
    // Tabs on top has no sidebar to try these in.
    const noSidebar = !!facts && facts.sidebar === false;
    note.hidden = !noSidebar;
    if (noSidebar) {
      setText(note, `Your window shows tabs on top, so the controls below aren’t there yet. ${isMac ? 'Choose View › Show Tabs Vertically' : 'Switch the tab strip to vertical tabs'}, then come back.`);
    }
    const newlyDone = facts ? LIVE.filter((item) => item.done(facts) && !live.done.has(item.id)) : [];
    for (const item of LIVE) {
      const row = list.querySelector(`[data-id="${item.id}"]`);
      const done = reached(item);
      row.dataset.done = done ? 'true' : 'false';
      row.classList.toggle('done', done);
      setText(row.querySelector('.tick'), done ? '✓' : '');
      setText(row.querySelector('.sr-only'), done ? ' (done)' : ' (not yet)');
      setText(row.querySelector('.check-how'), liveHow(item));
      const status = row.querySelector('.check-status');
      status.hidden = !facts;
      if (facts) {
        setText(status, item.folders && facts.foldersAvailable === false
                            ? 'Folders aren’t available in this window.' : item.status(facts));
      }
    }
    if (facts) {
      live.done = new Set(finished.map((item) => item.id));
      if (announceChanges && newlyDone.length) announce(`Done: ${newlyDone.map((item) => item.title).join(', ')}.`);
    }
  }
  function setLiveFacts(facts, announceChanges = true) {
    live.facts = facts;
    live.failed = false;
    updateLive(announceChanges);
  }
  function pollLive() {
    if (chapter !== 'live' || document.hidden) return;
    request('getLiveFacts').then((facts) => {
      if (chapter === 'live' && facts && !live.pinned) setLiveFacts(facts, live.facts !== null);
    }, () => {
      if (live.facts === null) { live.failed = true; updateLive(false); }
    });
  }
  function startLive() {
    live.done = new Set();
    live.facts = live.pinned ? live.facts : null;
    live.failed = false;
    clearInterval(live.timer);
    live.timer = setInterval(pollLive, 1500);
    pollLive();
  }
  function stopLive() { clearInterval(live.timer); live.timer = 0; }
  document.addEventListener('visibilitychange', () => { if (!document.hidden) pollLive(); });
  window.addEventListener('focus', pollLive);

  // --- The practice canvas -------------------------------------------------------
  function barRows() {
    const query = barQuery.trim().toLowerCase();
    const known = [...model.favorites, ...flatPinned(model.pinned), ...model.today];
    const rows = known.filter((id) => query && name(id).toLowerCase().includes(query))
        .map((id) => ({id, label: name(id), hint: 'Switch to Tab'}));
    if (query) rows.push({search: barQuery.trim(), label: `${barQuery.trim()}`, hint: 'Search'});
    return rows;
  }
  function flatPinned(entries) {
    return entries.flatMap((e) => e.type === 'tab' ? [e.id] : flatPinned(e.children));
  }
  let barInput = null;
  let barList = null;
  function runBarRow(row) {
    if (!row) return;
    barQuery = '';
    barSelected = 0;
    if (row.id) {
      act('open', row.id);  // redraws the page and a fresh, empty bar
      if (barInput) barInput.focus();
    } else {
      const message = `Crescent Browser would search the web for “${row.search}”.`;
      announce(message);
      const result = $('result');
      if (result) result.textContent = message;
      if (barInput) barInput.value = '';
      updateBarList();
    }
  }
  // Only the suggestions are redrawn while typing, so an input method's
  // composition in the field is never interrupted.
  function updateBarList() {
    if (!barInput || !barList) return;
    const rows = barRows();
    barSelected = Math.min(barSelected, Math.max(rows.length - 1, 0));
    barInput.setAttribute('aria-expanded', rows.length ? 'true' : 'false');
    if (rows.length) barInput.setAttribute('aria-activedescendant', `bar-row-${barSelected}`);
    else barInput.removeAttribute('aria-activedescendant');
    barList.hidden = !rows.length;
    barList.replaceChildren(...rows.map((row, index) => el('li', {class: 'bar-row', id: `bar-row-${index}`, role: 'option',
                                                                  'aria-selected': index === barSelected ? 'true' : 'false',
                                                                  onclick: () => runBarRow(row)},
                                                               el('span', {text: row.label}), el('span', {class: 'hint', text: row.hint}))));
  }
  function renderBar() {
    barInput = el('input', {type: 'text', 'aria-label': 'Practice command bar', placeholder: 'Search or Enter URL…',
                            role: 'combobox', 'aria-expanded': 'false', 'aria-controls': 'bar-rows',
                            'aria-autocomplete': 'list', 'data-key': 'bar',
                            autocomplete: 'off', spellcheck: 'false'});
    barInput.value = barQuery;
    barInput.addEventListener('input', () => { barQuery = barInput.value; barSelected = 0; updateBarList(); });
    barInput.addEventListener('keydown', (event) => {
      if (event.isComposing) return;
      if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
        event.preventDefault();
        const count = barRows().length;
        if (count) barSelected = (barSelected + (event.key === 'ArrowDown' ? 1 : count - 1)) % count;
        updateBarList();
      } else if (event.key === 'Enter') {
        event.preventDefault();
        runBarRow(barRows()[barSelected]);
      } else if (event.key === 'Escape' && barInput.value) {
        event.preventDefault();
        barInput.value = barQuery = '';
        barSelected = 0;
        updateBarList();
      }
    });
    barList = el('ul', {id: 'bar-rows', role: 'listbox', 'aria-label': 'Practice suggestions', hidden: true});
    updateBarList();
    return el('div', {class: 'bar cut'}, barInput, barList);
  }
  function pageFor(id) {
    if (!id) return el('div', {class: 'page'}, el('h3', {text: 'Nothing open'}), el('p', {text: 'Pick a tab in the practice sidebar.'}));
    return el('div', {class: 'page'}, el('h3', {text: name(id)}),
              el('p', {text: 'A practice page. Click tabs in the practice sidebar to switch between them.'}));
  }
  function renderCanvas() {
    const canvas = $('canvas');
    barInput = barList = null;
    if (chapter === 'tabs') {
      canvas.replaceChildren(pageFor(model.active));
    } else if (chapter === 'find') {
      canvas.replaceChildren(pageFor(model.active), renderBar());
    } else {
      const link = el('a', {href: '#', text: 'the trip’s itinerary', 'data-key': 'peek-link'});
      link.addEventListener('click', (event) => {
        event.preventDefault();
        event.stopPropagation();
        model.focus = 0;  // the link is in the left pane, which a click makes active
        if (event.shiftKey && keys('peek')) {
          model.peek = true;
          render('peek-open');
          announce('Peek: the itinerary opened in a card over the page. Escape closes it.');
        } else {
          render('peek-link');
          announce(keys('peek') ? 'Without Shift the link opens in this pane. Shift-click to Peek instead.'
                                : 'The link opens in this pane.');
        }
      });
      // A kept Peek shows here; otherwise the practice article with its link.
      const article = model.active === 'itinerary' ? pageFor('itinerary')
          : el('div', {class: 'page'}, el('h3', {text: 'Weekend trip'}),
               el('p', {}, 'Before you book, check ', link, '.'));
      const panes = model.split
          ? el('div', {class: 'panes', style: 'grid-template-columns:1fr 1fr'},
               [article, el('div', {class: 'page'}, el('h3', {text: 'New page'}), el('p', {text: 'The second pane of the split.'}))]
                   .map((content, index) => {
                     const choose = () => {
                       if (model.focus === index) return;
                       model.focus = index;
                       render(`pane-${index}`);
                       announce(`Working in the ${index ? 'right' : 'left'} pane.`);
                     };
                     const pane = el('div', {class: 'pane', tabindex: '0', role: 'group', 'data-key': `pane-${index}`,
                                             'aria-label': `${index ? 'Right' : 'Left'} pane${model.focus === index ? ', active' : ''}`,
                                             'aria-current': model.focus === index ? 'true' : 'false',
                                             onclick: choose});
                     pane.addEventListener('keydown', (event) => {
                       if (event.target === pane && (event.key === 'Enter' || event.key === ' ')) {
                         event.preventDefault();
                         choose();
                       }
                     });
                     pane.append(content);
                     return pane;
                   }))
          : article;
      const children = [panes];
      if (model.peek) {
        const close = () => { model.peek = false; render('peek-link'); announce('The Peek closed.'); };
        children.push(el('div', {class: 'peek', role: 'dialog', 'aria-label': 'Peek'},
            el('div', {class: 'peek-bar'},
               el('button', {type: 'button', 'data-key': 'peek-open', onclick: () => act('openPeek'), text: 'Open as Tab'}),
               el('button', {type: 'button', 'data-key': 'peek-close', onclick: close, text: 'Close'})),
            el('div', {class: 'page'}, el('h3', {text: 'Itinerary'}), el('p', {text: 'Friday: train at 6. Saturday: the coast.'}))));
      }
      canvas.replaceChildren(...children);
    }
  }

  // Redrawing replaces the controls, so the one that had focus (or `focusKey`)
  // gets it back afterwards.
  function render(focusKey) {
    const focused = document.activeElement;
    const key = focusKey || (focused && focused.dataset ? focused.dataset.key : undefined);
    document.querySelectorAll('.chapter').forEach((button) => {
      if (button.dataset.chapter === chapter) button.setAttribute('aria-current', 'step');
      else button.removeAttribute('aria-current');
    });
    $('chapter-title').textContent = CHAPTERS[chapter].title;
    $('chapter-intro').textContent = CHAPTERS[chapter].intro;
    $('lesson').replaceChildren(...(chapter === 'tabs' ? renderTabsLesson()
                                    : chapter === 'find' ? renderFindLesson()
                                    : chapter === 'live' ? renderLiveLesson() : renderSplitLesson()).filter(Boolean));
    document.querySelector('.stage').classList.toggle('live', chapter === 'live');
    if (chapter === 'live') {
      updateLive(false);
    } else {
      renderSidebar();
      renderCanvas();
    }
    model.just = null;
    if (key) {
      const target = document.querySelector(`[data-key="${CSS.escape(key)}"]`);
      if (target && !target.disabled) target.focus();
    }
  }
  function goLesson(delta) {
    lesson = Math.max(0, Math.min(LESSONS.length - 1, lesson + delta));
    render('lesson-title');  // focus reads the new lesson's title
  }
  function select(next, nextLesson = 0) {
    chapter = next;
    history.replaceState(null, '', '#' + chapter);
    if (next === 'live') startLive(); else stopLive();
    if (next === 'tabs') lesson = nextLesson;
    model.peek = false;
    render();
    $('chapter-title').focus();
  }

  window.addEventListener('hashchange', () => {
    const next = location.hash.slice(1);
    if (Object.hasOwn(CHAPTERS, next) && next !== chapter) select(next);
  });
  document.querySelectorAll('.chapter').forEach((button) =>
      button.addEventListener('click', () => { if (button.dataset.chapter !== chapter) select(button.dataset.chapter); }));
  $('reset').addEventListener('click', () => {
    reset();
    lesson = 0;
    barQuery = '';
    render();
    announce('The practice window is back to how it started.');
  });
  document.addEventListener('keydown', (event) => {
    if (event.key === 'Escape' && model.peek) {
      model.peek = false;
      render('peek-link');
      announce('The Peek closed.');
    }
  });

  // The page's own state, for the browser's tests: a fixed set of counts stands in for
  // the sidebar's (the real ones come from getLiveFacts).
  window.crescentGuide = {
    get chapter() { return chapter; },
    get live() { return {facts: live.facts, polling: !!live.timer}; },
    setFacts(facts) { live.pinned = !!facts; if (facts) setLiveFacts(facts); else pollLive(); },
  };

  const deepLink = location.hash.slice(1);
  if (Object.hasOwn(CHAPTERS, deepLink)) select(deepLink); else render();
  request('getGuide').then((info) => {
    if (!info) return;
    Object.assign(server, info);
    document.documentElement.dataset.mode = info.mode || 'spectrum';
    render();
  }, () => {});
})();
