// Replays one profile of scenario.mjs through the browser's own APIs.
const sleep = ms => new Promise(r => setTimeout(r, ms));
// Waits until the tab has committed `url` (when given) and finished loading.
async function loaded(tabId, timeout = 15000, url) {
  const end = Date.now() + timeout;
  while (Date.now() < end) {
    try {
      const t = await chrome.tabs.get(tabId);
      if (t.status === 'complete' && (!url || t.url === url)) return t;
    } catch { return null; }
    await sleep(100);
  }
  return chrome.tabs.get(tabId).catch(() => null);
}
async function bookmarks(spec, report) {
  const [root] = await chrome.bookmarks.getTree();
  const roots = root.children || [];
  report.roots = roots.map(r => ({id: r.id, title: r.title, existing: (r.children || []).length}));
  const add = async (parentId, node, path) => {
    try {
      const created = await chrome.bookmarks.create(node.url !== undefined ? {parentId, title: node.title, url: node.url} : {parentId, title: node.title});
      report.bookmarks++;
      if (node.children) for (const [i, c] of node.children.entries()) await add(created.id, c, `${path}/${i}`);
    } catch (e) { report.errors.push({path, title: node.title?.slice(0, 60), url: node.url?.slice(0, 80), error: String(e.message || e)}); }
  };
  for (const [index, key] of ['bar', 'other', 'mobile'].entries()) {
    const parent = roots[index];
    for (const [i, node] of (spec[key] || []).entries()) {
      if (!parent) { report.errors.push({path: `${key}/${i}`, error: 'no such root'}); continue; }
      await add(parent.id, node, `${key}/${i}`);
    }
  }
}
async function windows(spec, report) {
  for (const [wi, w] of spec.entries()) {
    try {
      const first = w.tabs[0];
      const win = await chrome.windows.create({url: first.history ? `${new URL(first.url).origin}/p/${first.history[0]}` : first.url, incognito: !!w.incognito,
                                               type: w.type || 'normal', focused: true});
      if (w.incognito) {
        // An extension not allowed in Incognito gets no window back.
        report.windows.push({index: wi, incognito: true, returned: !!win});
        // Not allowed into Incognito: other tabs go through windows.create too.
        for (const t of w.tabs.slice(1)) await chrome.windows.create({url: t.url, incognito: true}).catch(e => report.errors.push({window: wi, error: String(e.message || e)}));
        continue;
      }
      report.windows.push({index: wi, id: win.id, incognito: win.incognito, type: win.type});
      const tabs = [win.tabs?.[0]?.id ?? (await chrome.tabs.query({windowId: win.id}))[0].id];
      for (const t of w.tabs.slice(1)) {
        const created = await chrome.tabs.create({windowId: win.id, url: t.history ? `${new URL(t.url).origin}/p/${t.history[0]}` : t.url, active: false});
        tabs.push(created.id);
      }
      for (const [i, t] of w.tabs.entries()) {
        const id = tabs[i];
        if (t.history) {
          const base = new URL(t.url).origin;
          await loaded(id, 15000, `${base}/p/${t.history[0]}`);
          for (const slug of t.history.slice(1)) { await chrome.tabs.update(id, {url: `${base}/p/${slug}`}); await loaded(id, 15000, `${base}/p/${slug}`); }
          for (let b = 0; b < (t.back || 0); b++) {
            const want = `${base}/p/${t.history[t.history.length - 2 - b]}`;
            await chrome.tabs.goBack(id).catch(e => report.errors.push({window: wi, tab: i, op: 'back', error: String(e.message || e)}));
            await loaded(id, 15000, want);
          }
        }
      }
      for (const id of tabs) await loaded(id, 8000);
      // Pin first (pinned tabs move to the front), then group.
      for (const [i, t] of w.tabs.entries()) if (t.pinned) await chrome.tabs.update(tabs[i], {pinned: true}).catch(e => report.errors.push({window: wi, tab: i, op: 'pin', error: String(e.message || e)}));
      for (const [key, g] of Object.entries(w.groups || {})) {
        const ids = w.tabs.map((t, i) => t.group === key ? tabs[i] : null).filter(x => x !== null);
        try {
          const groupId = await chrome.tabs.group({tabIds: ids, createProperties: {windowId: win.id}});
          await chrome.tabGroups.update(groupId, {title: g.title, color: g.color});
          report.groups.push({window: wi, key, groupId});
        } catch (e) { report.errors.push({window: wi, group: key, op: 'group', error: String(e.message || e)}); }
      }
      const active = w.tabs.findIndex(t => t.active);
      if (active >= 0) await chrome.tabs.update(tabs[active], {active: true});
      for (const [i, t] of w.tabs.entries()) if (t.discard) await chrome.tabs.discard(tabs[i]).catch(e => report.errors.push({window: wi, tab: i, op: 'discard', error: String(e.message || e)}));
      // Collapse last: a collapsed group can't take the active tab.
      for (const [key, g] of Object.entries(w.groups || {})) {
        const entry = report.groups.find(x => x.window === wi && x.key === key);
        if (entry && g.collapsed) await chrome.tabGroups.update(entry.groupId, {collapsed: true}).catch(e => report.errors.push({window: wi, group: key, op: 'collapse', error: String(e.message || e)}));
      }
    } catch (e) { report.errors.push({window: wi, error: String(e.message || e)}); }
  }
}
globalThis.runScenario = async (profile) => {
  const report = {bookmarks: 0, windows: [], groups: [], errors: []};
  const before = (await chrome.windows.getAll()).map(w => w.id);
  await bookmarks(profile.bookmarks, report);
  await windows(profile.windows, report);
  // A tab that was closed, so the session has a closed entry too.
  for (const t of profile.closedTabs || []) {
    const win = report.windows.find(w => !w.incognito && w.type === 'normal');
    if (!win) break;
    const tab = await chrome.tabs.create({windowId: win.id, url: t.url, active: false});
    await loaded(tab.id); await chrome.tabs.remove(tab.id);
  }
  for (const id of before) await chrome.windows.remove(id).catch(() => {});
  await sleep(500);
  report.final = (await chrome.windows.getAll({populate: true})).map(w => ({type: w.type, incognito: w.incognito,
    tabs: w.tabs.map(t => ({url: t.url?.slice(0, 120), pinned: t.pinned, groupId: t.groupId, discarded: t.discarded}))}));
  report.finalGroups = await chrome.tabGroups.query({});
  return report;
};
globalThis.ready = true;
