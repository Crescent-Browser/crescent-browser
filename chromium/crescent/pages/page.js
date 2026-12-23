// Copyright 2026 Crescent Authors. MIT License.
// Draws a page of yours from the dictionary of crescent/pages_view.h. Every text of it is set as text (textContent): no section's words can become markup. The
// browser sends the whole page again when anything in it changes; only the sections that differ are drawn again, so a frame is not loaded twice for another's news.
'use strict';
(() => {
  const make = (tag, className, text) => {
    const node = document.createElement(tag);
    if (className) node.className = className;
    if (text !== undefined && text !== '') node.textContent = String(text);
    return node;
  };

  const isWebAddress = (address) => {
    try {
      const protocol = new URL(address).protocol;
      return protocol === 'http:' || protocol === 'https:';
    } catch {
      return false;
    }
  };

  const dayFormat = {weekday: 'short', month: 'short', day: 'numeric'};
  const timeFormat = {hour: 'numeric', minute: '2-digit'};

  // "2026-12-22" as that day here, whatever the zone.
  const dayOf = (text) => {
    const [year, month, day] = String(text).split('-').map(Number);
    return new Date(year, month - 1, day).toLocaleDateString(undefined, dayFormat);
  };

  // When an item was published, or an event is.
  function timeOf(item) {
    if (item.day) return item.lastDay ? `${dayOf(item.day)} \u2013 ${dayOf(item.lastDay)}` : dayOf(item.day);
    if (typeof item.when !== 'number') return '';
    const start = new Date(item.when * 1000);
    const text = start.toLocaleString(undefined, {...dayFormat, ...timeFormat});
    if (typeof item.end !== 'number' || item.end <= item.when) return text;
    const end = new Date(item.end * 1000);
    return `${text} \u2013 ${end.toDateString() === start.toDateString() ? end.toLocaleTimeString(undefined, timeFormat) : end.toLocaleString(undefined, {...dayFormat, ...timeFormat})}`;
  }

  // What the page loads from, and the person's OK for it. The browser takes the OK only from a click.
  function consentOf(page) {
    const consent = page.consent;
    const node = document.getElementById('consent');
    const key = JSON.stringify(consent || null);
    if (node.drawn === key) return;
    node.drawn = key;
    node.hidden = !consent;
    node.replaceChildren();
    if (!consent) return;
    // "secret:NAME" is a calendar whose address the person keeps as a secret.
    const names = consent.hosts.map(host => host.startsWith('secret:') ? `the address in your secret ${host.slice(7)}` : host);
    const hosts = names.length > 1 ? `${names.slice(0, -1).join(', ')} and ${names.at(-1)}` : names[0];
    node.dataset.allowed = String(consent.allowed);
    node.append(make('span', '', consent.allowed ? `Loads from ${hosts}.` : `${page.title} loads from ${hosts}. Nothing is fetched until you allow it.`));
    const button = make('button', '', consent.allowed ? 'Stop loading' : 'Allow');
    button.type = 'button';
    button.addEventListener('click', () => chrome.send(consent.allowed ? 'pageRevoke' : 'pageAllow', consent.allowed ? [] : [consent.hosts]));
    node.append(button);
  }

  // What of the person's history the page reads, and their OK for it, which is its own. The browser takes it only from a click.
  function historyOf(page) {
    const history = page.history;
    const node = document.getElementById('history');
    const key = JSON.stringify(history || null);
    if (node.drawn === key) return;
    node.drawn = key;
    node.hidden = !history;
    node.replaceChildren();
    if (!history) return;
    const hosts = history.hosts.length > 1 ? `${history.hosts.slice(0, -1).join(', ')} and ${history.hosts.at(-1)}` : history.hosts[0];
    node.dataset.allowed = String(history.allowed);
    const words = history.allowed ?
        `Reads your history of ${hosts}, on this computer only, to show what you have not opened.` :
        `${page.title} reads your history of ${hosts}, on this computer only, to show what you have not opened. Your history is not read until you allow it.`;
    node.append(make('span', '', words));
    const button = make('button', '', history.allowed ? 'Stop reading history' : 'Allow history');
    button.type = 'button';
    button.addEventListener('click', () => chrome.send(history.allowed ? 'pageHistoryRevoke' : 'pageHistoryAllow', history.allowed ? [] : [history.hosts]));
    node.append(button);
  }

  function list(section) {
    const node = make('ul', 'list');
    for (const item of section.items) {
      const row = make('li', `tone-${item.tone}`);
      const words = make('div', 'words');
      if (item.url && isWebAddress(item.url)) {
        const link = make('a', 'name', item.title);
        link.href = item.url;
        link.rel = 'noreferrer noopener';
        words.append(link);
      } else {
        words.append(make('span', 'name', item.title));
      }
      const under = [timeOf(item), item.subtitle].filter(Boolean).join(' \u00b7 ');
      if (under) words.append(make('span', 'subtitle', under));
      row.append(words);
      if (item.badge) row.append(make('span', 'badge', item.badge));
      node.append(row);
    }
    return node;
  }

  function table(section) {
    const node = make('table');
    const head = node.createTHead().insertRow();
    for (const heading of section.columns) head.append(make('th', '', heading));
    const body = node.createTBody();
    for (const cells of section.rows) {
      const row = body.insertRow();
      for (const cell of cells) row.insertCell().textContent = cell;
    }
    return node;
  }

  function stats(section) {
    const node = make('dl', 'stats');
    for (const stat of section.stats) {
      const one = make('div', 'stat');
      one.append(make('dt', '', stat.label), make('dd', 'value', stat.value));
      if (stat.delta) one.append(make('dd', 'delta', stat.delta));
      node.append(one);
    }
    return node;
  }

  function frame(section) {
    const node = make('iframe');
    // Nothing is allowed in it: no script, no form, no window, an origin of its own.
    node.setAttribute('sandbox', '');
    node.setAttribute('referrerpolicy', 'no-referrer');
    node.title = section.title || section.id;
    node.src = section.frame;
    return node;
  }

  const layouts = {
    list,
    table,
    stat: stats,
    text: (section) => make('p', 'paragraph', section.text),
    frame,
  };

  function drawSection(section) {
    const node = make('section', `state-${section.state}`);
    node.dataset.id = section.id;
    node.dataset.kind = section.kind;
    node.dataset.state = section.state;
    node.append(make('h2', '', section.title || section.id));
    if (section.state === 'ok' && Object.hasOwn(layouts, section.layout)) {
      node.append(layouts[section.layout](section));
    } else {
      node.append(make('p', 'message', section.state === 'waiting' ? `Needs your OK. ${section.message}` : section.message));
    }
    if (section.note) node.append(make('p', 'note', section.note));
    if (typeof section.updated === 'number') node.append(make('p', 'updated', `Updated ${new Date(section.updated * 1000).toLocaleString()}`));
    return node;
  }

  function draw(page) {
    // An address that is no page's is answered with nothing to draw.
    if (!page || typeof page !== 'object' || !page.state) return;
    document.body.dataset.state = page.state;
    document.title = page.title || 'Page';
    document.getElementById('title').textContent = page.title || '';
    const problem = document.getElementById('problem');
    problem.textContent = page.problem || '';
    problem.hidden = !page.problem;
    consentOf(page);
    historyOf(page);
    const notes = document.getElementById('notes');
    notes.replaceChildren(...(page.notes || []).map((note) => make('li', '', note)));
    notes.hidden = !notes.childElementCount;

    const sections = document.getElementById('sections');
    sections.dataset.columns = String(page.columns || 1);
    const before = new Map([...sections.children].map((node) => [node.dataset.id, node]));
    const wanted = (page.sections || []).map((section) => {
      const key = JSON.stringify(section);
      const old = before.get(section.id);
      if (old && old.drawn === key) return old;
      const node = drawSection(section);
      node.drawn = key;
      if (old) {
        old.replaceWith(node);
        before.delete(section.id);
      }
      return node;
    });
    for (const node of [...sections.children]) if (!wanted.includes(node)) node.remove();
    // Moved only when its place changed: moving a frame loads it again.
    wanted.forEach((node, place) => {
      if (sections.children[place] !== node) sections.insertBefore(node, sections.children[place] || null);
    });
  }

  const cr = (window.cr = window.cr || {});
  cr.webUIResponse = (id, succeeded, response) => {
    if (id === 'page' && succeeded) draw(response);
  };
  cr.webUIListenerCallback = (event, page) => {
    if (event === 'page-changed') draw(page);
  };
  // The browser takes the page's name from this document's own address.
  chrome.send('pageReady', ['page']);
})();
