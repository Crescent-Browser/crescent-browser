// node compare.mjs <browser_import_smoke> <source name> <data dir> [--bookmarks-only]
// Imports one browser's data folder with Crescent's importer (the same reader,
// decoder and parser the app uses), reduces it to canonical lines, and diffs
// them against what scenario.mjs put into that browser.
import {execFileSync} from 'node:child_process';
import {BASE, scenario} from './scenario.mjs';

const [smoke, source, dir, ...flags] = process.argv.slice(2);
const bookmarksOnly = flags.includes('--bookmarks-only');
const norm = url => {
  if (!url) return '';
  // Each browser rewrites chrome:// to its own name for the same pages.
  url = url.replace(/^(edge|brave|vivaldi|opera):\/\//, 'chrome://');
  try { if (/^(https?|ftp|file):/i.test(url)) return new URL(url).href; } catch {}
  return url;
};
const clip = s => (s.length > 90 ? `${s.slice(0, 60)}…(${s.length})` : s);

// --- expected ---------------------------------------------------------------
// What Crescent should make of a name: shortened past 4096 bytes, and an
// unnamed page named after its host.
const enc = new TextEncoder(), dec = new TextDecoder();
const named = (title, url) => {
  let t = title;
  if (enc.encode(t).length > 4096) {
    let bytes = enc.encode(t).slice(0, 4096);
    while (bytes.length && (bytes[bytes.length - 1] & 0xc0) === 0x80) bytes = bytes.slice(0, -1);
    t = dec.decode(bytes).replace(/\uFFFD$/, '');
  }
  if (!t && url) { try { t = new URL(url).hostname; } catch { t = url; } }
  return t;
};
function expectedBookmarks(profile) {
  const lines = [];
  const walk = (nodes, path) => nodes.forEach(n => {
    const title = named(n.title, n.url);
    if (n.children) { lines.push(`${path}/${title}/`); walk(n.children, `${path}/${title}`); }
    else if (n.url.length <= 65536) lines.push(`${path}/${title} | ${norm(n.url)}`);
  });
  // Extensions can't create in an empty Mobile root; scripted runs skip it.
  for (const root of flags.includes('--no-mobile') ? ['bar', 'other'] : ['bar', 'other', 'mobile']) walk(profile.bookmarks[root] || [], root);
  return lines;
}
function expectedWindows(profile) {
  return profile.windows.filter(w => !w.incognito && (w.type || 'normal') === 'normal').map(w => {
    const lines = [];
    const seen = new Set();
    for (const t of w.tabs) {
      const url = t.history ? t.url.replace(/[^/]+$/, t.history[t.history.length - 1 - (t.back || 0)]) : t.url;
      const where = t.pinned ? 'saved' : t.group ? 'saved' : 'today';
      if (t.group && !seen.has(t.group)) {
        seen.add(t.group);
        const g = w.groups[t.group];
        lines.push(`folder ${JSON.stringify(g.title || 'Tab group')}${g.collapsed ? ' collapsed' : ''}`);
      }
      lines.push(`${t.group ? '  ' : ''}${where} ${norm(url)}`);
    }
    return lines;
  });
}

// --- actual -----------------------------------------------------------------
// Scripted runs use the mock keychain, so their encrypted copies are read with it.
const dump = JSON.parse(execFileSync(smoke, [`--snapshot-directory=${dir}`, `--source=${source}`, '--dump', '--use-mock-keychain'],
                                     {encoding: 'utf8', maxBuffer: 256 << 20, stdio: ['ignore', 'pipe', 'pipe']}));
function actual(library) {
  const nodes = library.nodes;
  const byId = new Map(nodes.map(n => [n.id, n]));
  const bookmarks = [];
  const rootName = key => ({bookmark_bar: 'bar', other: 'other', synced: 'mobile'})[key.split('/')[1]] ?? key.split('/')[1];
  const path = n => {
    const parts = [];
    for (let p = byId.get(n.parent_id); p; p = byId.get(p.parent_id)) parts.unshift(p);
    // parts[0] is the source root folder ("Bookmarks bar", "Favorites bar", …).
    return [rootName(n.source_key), ...parts.slice(1).map(p => p.title)].join('/');
  };
  for (const n of nodes.filter(n => n.category === 'bookmark' && n.source_key.split('/').length > 2))
    bookmarks.push(n.kind === 'folder' ? `${path(n)}/${n.title}/` : `${path(n)}/${n.title} | ${norm(n.url)}`);
  const windows = new Map();
  for (const n of nodes.filter(n => n.source_key.startsWith('session/'))) {
    const w = n.source_key.split('/')[1];
    if (!windows.has(w)) windows.set(w, []);
    const nested = n.parent_id && byId.get(n.parent_id)?.source_key.startsWith('session/');
    windows.get(w).push(n.kind === 'folder'
      ? `folder ${JSON.stringify(n.title)}${n.collapsed ? ' collapsed' : ''}`
      : `${nested ? '  ' : ''}${n.category} ${norm(n.url)}`);
  }
  return {bookmarks, windows: [...windows.values()], issues: library.issues, extensions: library.extensions};
}

// Bookmarks another browser imported may sit under an extra folder ("Imported
// from Chrome"): re-root them at the folder that holds the scenario's "Daily".
function reroot(lines) {
  const anchor = lines.find(l => /\/Daily\/$/.test(l));
  if (!anchor) return {lines, prefix: ''};
  const prefix = anchor.slice(0, -'Daily/'.length);
  if (prefix === 'bar/') return {lines, prefix: ''};
  return {prefix, lines: lines.filter(l => l.startsWith(prefix)).map(l => `bar/${l.slice(prefix.length)}`)};
}
function diff(expected, got) {
  const count = list => list.reduce((m, l) => m.set(l, (m.get(l) || 0) + 1), new Map());
  const e = count(expected), g = count(got), missing = [], extra = [];
  for (const [l, n] of e) for (let i = (g.get(l) || 0); i < n; i++) missing.push(l);
  for (const [l, n] of g) for (let i = (e.get(l) || 0); i < n; i++) extra.push(l);
  const order = missing.length || extra.length ? null : expected.join('\n') === got.join('\n');
  return {missing, extra, order};
}

const report = {source, dir, profiles: []};
const spec = scenario().profiles;
for (const library of dump.profiles) {
  const profile = spec.find(p => p.dir === library.source_profile);
  const got = actual(library);
  const entry = {profile: library.source_profile, name: library.name, expectedName: profile?.name};
  if (!profile) { entry.unexpected = true; entry.nodes = library.nodes.length; report.profiles.push(entry); continue; }
  const {lines, prefix} = reroot(got.bookmarks);
  entry.bookmarkPrefix = prefix;
  entry.bookmarks = diff(expectedBookmarks(profile), lines);
  // Bookmarks a browser ships with (Vivaldi's and Opera's Speed Dials) are
  // the person's too, but not the scenario's: counted, not diffed.
  const ours = l => l.includes(BASE) || expectedBookmarks(profile).includes(l);
  const vendor = entry.bookmarks.extra.filter(l => !ours(l) && !l.endsWith('/'));
  entry.bookmarks.extra = entry.bookmarks.extra.filter(l => ours(l) || (l.endsWith('/') && !vendor.some(v => v.startsWith(l))));
  if (vendor.length) entry.vendorBookmarks = vendor.length;
  if (!bookmarksOnly) {
    const want = expectedWindows(profile), have = got.windows;
    // Windows are matched by their first saved or today page.
    const key = w => w.find(l => /^(saved|today) /.test(l.trim())) || '';
    entry.windows = {expected: want.length, got: have.length, diffs: []};
    for (const w of want) {
      const match = have.find(h => key(h) === key(w)) || have.find(h => h.some(l => w.includes(l))) || [];
      const d = diff(w, match);
      if (d.missing.length || d.extra.length || d.order === false) entry.windows.diffs.push({first: clip(key(w)), ...d});
    }
    entry.windows.unmatched = have.filter(h => !want.some(w => key(w) === key(h))).map(h => h.map(clip));
  }
  entry.issues = [...new Set(got.issues.map(i => i.reason))];
  entry.extensions = got.extensions.map(x => `${x.name ?? x.id} (${x.from_webstore ? 'store' : 'not store'}, ${x.disabled ? 'off' : 'on'})`);
  report.profiles.push(entry);
}
for (const p of spec) if (!dump.profiles.some(l => l.source_profile === p.dir)) report.profiles.push({profile: p.dir, missingProfile: true});
const pretty = v => JSON.stringify(v, (k, x) => typeof x === 'string' ? clip(x) : x, 1);
console.log(pretty(report));
