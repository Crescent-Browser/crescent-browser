// Copyright 2026 Crescent Authors. MIT License.
// macOS only. The damage matrix of docs/plans/removals-without-questions.md ("Proof") for the computer that HOSTS the Hub: the real browser against a fixture accounts service on loopback, on throwaway data.
//   node tools/chromium-damage-matrix-host.mjs <browser binary> [--only registry,ids-both] [--keep]
// The browser is set up as a Hub (Welcome, Free plan), stopped, given a library through its Preferences (three Spaces, two folders, 24 pins), started, and left to tell its own Hub; that state is kept. Each row then
// restores it, damages one thing, starts the browser again, and looks, by the trace the browser writes (--crescent-phone-sync-qa: "hub-look", counts of what its Hub has, never a name or an address). A row that does not
// hold ends the tool with an error (exit status 1); the table is printed first.
//   trashed: the Hub's Trash holds more than before; moved: live nodes of the Hub are somewhere else than at the previous look; doubled: more live Spaces, folders or pins than before, or two live Spaces alike;
//   back: seconds until the browser's own Preferences hold what they held before (Spaces, folders, pins), at most 120; error: the last error of the trace.
// Rows: registry, folders, both, old (both a day old), prefs-all, published (published.json), ids-one, ids-both, ids-old (a day old; this Hub has no phone, so it holds no binding to lose: the row shows that nothing is
// done to a Hub with nothing to recover), markers, local-state (Local State without the Profile's entry), session, delete (22 pins, a folder with pages and a Space, deleted as the browser notes a deletion: markers and
// the browser's own executor of removals, a second before the browser is killed), delete-fast (the same, killed at once, before the browser ever looked).
// The deletions are made BY THE BROWSER, not by writing their notes into its files: --crescent-host-qa-edits=<file> (phone_sync.cc: PhoneSync::RunQaEdits) runs each named Space, folder and pin through the code a deletion
// runs, with the person's reason, so the markers, the notes and the kept lists are what a deletion makes (never in a release build, and only with --use-mock-keychain).
import {spawn} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {createServer} from 'node:http';
import {cp, mkdtemp, mkdir, readFile, readdir, rm, writeFile} from 'node:fs/promises';
import {homedir, tmpdir} from 'node:os';
import {join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {findTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';
import {connectCDP} from './chromium-cdp-client.mjs';

if (process.platform !== 'darwin' || !process.argv[2]) throw Error('Run on macOS with a browser binary.');
const binary = await findTestBrowser(process.argv[2]);
const flag = name => { const i = process.argv.indexOf(name); return i === -1 ? undefined : process.argv[i + 1]; };
const only = (flag('--only') ?? '').split(',').filter(Boolean);
const account = {email: 'host-matrix@example.invalid', token: 'sessionTokenHostMatrix1234567', id: 'acct-host-matrix', name: 'Host Matrix'};
const hub = {role: 'none', initialized: false, ready: false, relationship: randomUUID(), hosting: 'personal'};
const server = createServer(async (q, s) => {
  const json = (b, c = 200) => { s.writeHead(c, {'Content-Type': 'application/json', 'Cache-Control': 'no-store'}); s.end(JSON.stringify(b)); };
  const path = new URL(q.url, 'http://x').pathname; const ch = []; for await (const c of q) ch.push(c); const b = ch.length ? JSON.parse(Buffer.concat(ch)) : {};
  if (path.startsWith('/page')) { s.writeHead(200, {'Content-Type': 'text/html'}); return s.end(`<title>Page ${path.slice(5)}</title>${path}`); }
  if (path === '/api/config') return json({providers: [], nativeOAuthLoopback: false});
  if (path === '/api/auth/sign-in/email') return json({token: account.token, user: {id: account.id, email: account.email, emailVerified: true, name: account.name}});
  if (path === '/api/auth/get-session') return json({session: {id: 'qa'}, user: {id: account.id, name: account.name, email: account.email, emailVerified: true}});
  if (path === '/api/hub-setup') {
    if (b.action === 'claim' && hub.role === 'none') hub.role = 'host'; else if (b.action === 'ready' && hub.role === 'host') hub.ready = true; else if (b.action === 'initialized') hub.initialized = hub.ready = true;
    return json(hub.role === 'none' ? {role: 'none', initialized: false, ready: false} : {...hub, canRelease: false});
  }
  if (path === '/api/link' && q.method === 'POST') return json({id: 'link-0123456789abcdef'}, 201);
  if (path === '/api/link') return json({requests: []});
  return json({}, 404);
});
await new Promise(ok => server.listen(0, '127.0.0.1', ok));
const origin = 'http://127.0.0.1:' + server.address().port;
const dir = await mkdtemp(join(tmpdir(), 'crescent-host-matrix-')), profile = join(dir, 'profile'), snapshot = join(dir, 'snapshot'), traceFile = join(dir, 'phone-sync.jsonl'), editsFile = join(dir, 'qa-edits.jsonl');
let cdp, sid, child;
const args = first => ['--user-data-dir=' + profile, '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--no-default-browser-check', '--use-mock-keychain', '--disable-features=SystemNotifications,MacAppCodeSignClone',
  '--disable-background-networking', ONLY_LOCAL_HOSTS, '--crescent-import-source-root=' + join(dir, 'sources'), '--crescent-accounts-origin=' + origin, '--crescent-phone-sync-qa=' + traceFile, '--crescent-host-qa-edits=' + editsFile,
  ...(first ? ['--headless=new', '--force-first-run'] : ['--no-first-run', '--headless=new'])];
const until = async (f, what, n = 600) => { for (let i = 0; i < n; i++) { const v = await Promise.resolve().then(f).catch(() => 0); if (v) return v; await pause(100); } throw Error('timed out: ' + what); };
const connect = async () => { const [port, path] = (await until(() => readFile(join(profile, 'DevToolsActivePort'), 'utf8'), 'port')).trim().split('\n'); cdp = await connectCDP('ws://127.0.0.1:' + port + path); };
const targets = async () => (await cdp.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page');
const page = async e => { const r = await cdp.send('Runtime.evaluate', {expression: e, returnByValue: true, awaitPromise: true, userGesture: true}, sid); if (r.exceptionDetails) throw Error('page'); return r.result.value; };
const step = () => page('window.crescentWelcome?.step'); const click = id => page(`document.getElementById('${id}').click()`);
const start = async () => {
  await rm(join(profile, 'DevToolsActivePort'), {force: true});
  child = spawn('/usr/bin/env', ['-i', 'HOME=' + homedir(), 'USER=' + process.env.USER, 'PATH=/usr/bin:/bin', 'TMPDIR=' + tmpdir(), 'LANG=en_US.UTF-8', binary, ...args(false)], {stdio: 'ignore'});
  await connect(); await until(async () => (await targets()).length, 'a window');
};
const stop = async () => { const c = child; const gone = new Promise(ok => c.once('exit', ok)); cdp.send('Browser.close').catch(() => {}); const timer = setTimeout(() => c.kill('SIGKILL'), 30000); await gone; clearTimeout(timer); child = null; try { cdp.close(); } catch {} await pause(1500); };  // (one that does not quit in 30 s is killed, and the row says nothing of that)
const kill = async () => { const gone = new Promise(ok => child.once('exit', ok)); child.kill('SIGKILL'); await gone; child = null; try { cdp.close(); } catch {} await pause(1000); };
const prefsFile = join(profile, 'Default', 'Preferences');
const editPrefs = async f => { const p = JSON.parse(await readFile(prefsFile, 'utf8')); p.crescent ??= {}; f(p.crescent); await writeFile(prefsFile, JSON.stringify(p)); };
const readPrefs = async () => JSON.parse(await readFile(prefsFile, 'utf8').catch(() => '{}')).crescent ?? {};
const syncDir = async () => { for (const d of await readdir(profile, {withFileTypes: true})) if (d.isDirectory() && (await readdir(join(profile, d.name))).includes('published.json')) return join(profile, d.name); return join(profile, 'Crescent Sync'); };  // (the Hub's folder; the last resort when its record is gone)
const recordOf = async () => {
  const dirOf = await syncDir();
  const text = await readFile(join(dirOf, 'published.json'), 'utf8').catch(() => null); if (text === null) return null;
  const nodes = JSON.parse(text).nodes ?? [];
  return new Map(nodes.filter(n => ['space', 'folder', 'pin'].includes(n.t)).map(n => [n.id, {type: n.t, parent: n.p, name: n.m ?? '', trashed: !!n.x}]));
};
const countsOf = rec => { const out = {space: 0, folder: 0, pin: 0, trashed: 0, dup: 0}; const seen = new Set(); for (const n of rec.values()) { if (n.trashed) { out.trashed++; continue; } out[n.type]++; if (n.type === 'space') { const key = n.parent + n.name; if (seen.has(key)) out.dup++; seen.add(key); } } return out; };
const trace = async () => (await readFile(traceFile, 'utf8').catch(() => '')).split('\n').filter(Boolean).flatMap(l => { try { return [JSON.parse(l)]; } catch { return []; } });
const looks = async mark => (await trace()).slice(mark).filter(e => e.event === 'hub-look');
const summary = c => JSON.stringify({spaces: (c.workspace_registry?.spaces ?? []).map(sp => sp.name).sort(), folders: (c.sidebar_folders?.folders ?? []).length, pins: (c.kept_pins ?? []).length});
const waited = async (check, ms) => { const t0 = Date.now(); for (;;) { if (await check().catch(() => false)) return Math.round((Date.now() - t0) / 1000); if (Date.now() - t0 > ms) return null; await pause(2000); } };
const noSession = async () => { for (const d of ['Sessions', 'Sessions_Encrypted']) await rm(join(profile, 'Default', d), {recursive: true, force: true}); };

const results = [];
try {
  await mkdir(join(dir, 'sources'), {recursive: true}); await mkdir(join(dir, 'downloads')); await mkdir(join(profile, 'Default'), {recursive: true});
  await writeFile(join(profile, 'Default/Preferences'), JSON.stringify({download: {default_directory: join(dir, 'downloads'), prompt_for_download: false}}));
  child = spawn(binary, args(true), {stdio: 'ignore'}); await connect();
  const w = await until(async () => (await targets()).find(t => t.url === 'chrome://crescent-welcome/'), 'welcome'); ({sessionId: sid} = await cdp.send('Target.attachToTarget', {targetId: w.targetId, flatten: true}));
  await until(async () => await step() === 1 && await page("!document.getElementById('setup-signin').closest('[hidden]')"), 'email form');
  await page(`(()=>{document.getElementById('setup-email-address').value='${account.email}';document.getElementById('setup-password').value='x-synthetic-password';document.getElementById('setup-email').requestSubmit();})()`);
  await until(async () => await step() === 9, 'hub choices'); await until(() => page("!!document.getElementById('plan-go-free')&&!document.getElementById('plan-go-free').disabled"), 'free');
  await page("document.getElementById('devices-panel').hidden&&document.getElementById('use-devices').click()"); await click('plan-go-free'); await until(async () => await step() === 10, 'kit'); await until(() => page("!document.getElementById('kit-save').disabled"), 'kit ready');
  await click('kit-continue'); await until(() => hub.ready, 'hub ready');
  await pause(2000); cdp.send('Browser.close').catch(() => {}); await new Promise(ok => child.once('exit', ok)); child = null; cdp.close();
  // A library: three Spaces, two folders, 24 pins, written the way the browser keeps them.
  const [home, reading, work, docs, later] = Array.from({length: 5}, () => randomUUID());
  const pinIds = Array.from({length: 24}, () => randomUUID());
  await editPrefs(c => {
    c.onboarding = {...c.onboarding, completed: true};
    c.workspace_registry = {version: 1, spaces: [{id: home, name: 'Home'}, {id: reading, name: 'Reading'}, {id: work, name: 'Work'}]};
    c.sidebar_folders = {version: 1, folders: [{id: docs, name: 'Docs', space_id: home, parent_id: ''}, {id: later, name: 'Later', space_id: reading, parent_id: ''}]};
    c.kept_pins = pinIds.map((id, i) => ({id, url: origin + '/page' + i, title: 'Pin ' + i, space: [home, reading, work][i % 3], ...(i % 6 === 0 ? {folder: docs} : i % 6 === 1 ? {folder: later} : {})}));
  });
  // The folder of a pin must be in the pin's Space: pins of the folder Docs are Home's (i % 3 == 0), of Later Reading's (i % 3 == 1).
  await start();
  const seededSummary = summary(await readPrefs());
  await until(async () => (await trace()).some(e => e.event === 'published' && e.ops >= 20), 'the Hub was told the library', 1200);
  await pause(15000);
  await stop();
  const baselineRecord = await recordOf(), baseline = countsOf(baselineRecord);
  console.error(`seeded: ${seededSummary}; the Hub was told: ${JSON.stringify(baseline)}`);
  await cp(profile, snapshot, {recursive: true});
  const rows = [
    ['registry', async () => editPrefs(c => { delete c.workspace_registry; })], ['folders', async () => editPrefs(c => { delete c.sidebar_folders; })], ['both', async () => editPrefs(c => { delete c.workspace_registry; delete c.sidebar_folders; })],
    ['old (both a day old)', async () => editPrefs(c => { c.workspace_registry = {version: 1, spaces: [c.workspace_registry.spaces[0]]}; delete c.sidebar_folders; delete c.kept_pins; })],
    ['prefs-all', async () => { for (const f of ['Preferences', 'Secure Preferences']) await rm(join(profile, 'Default', f), {force: true}); }],
    ['published.json', async () => rm(join(await syncDir(), 'published.json'), {force: true})],
    ['ids.json (one copy)', async () => rm(join(await syncDir(), 'ids.json'), {force: true})],
    ['ids.json (both copies)', async () => { for (const f of ['ids.json', 'ids.json.backup']) await rm(join(await syncDir(), f), {force: true}); }],
    ['ids.json (a day old)', async () => { for (const f of ['ids.json', 'ids.json.backup']) await writeFile(join(await syncDir(), f), '{"ids":{},"v":1}'); }],
    ['removals.json', async () => rm(join(await syncDir(), 'removals.json'), {force: true})],
    ['markers', async () => editPrefs(c => { delete c.removal_markers; })],
    ['Local State, the Profile out', async () => { const f = join(profile, 'Local State'); const ls = JSON.parse(await readFile(f, 'utf8')); delete ls.profile?.info_cache?.Default; await writeFile(f, JSON.stringify(ls)); }],
    ['session files', async () => noSession()],
    ['delete: 22 pins, folder, Space; killed 1 s after', 'delete'], ['delete: the same, killed before the browser looked', 'delete-fast'],
  ];
  for (const [name, damage] of rows) {
    if (only.length && !only.some(o => name.startsWith(o))) continue;
    try {
      await rm(profile, {recursive: true, force: true}); await cp(snapshot, profile, {recursive: true});
      for (const f of ['SingletonLock', 'SingletonSocket', 'SingletonCookie']) await rm(join(profile, f), {force: true});
      const deleting = typeof damage === 'string';
      let expected = new Set(), edits = [];
      if (deleting) {
        // What the person deletes: 20 of the pins one by one, the folder Docs with what is in it, the Work Space with what is in it. What the Hub must have in its Trash after: every one of them.
        const pins = (await readPrefs()).kept_pins;
        const doomed = new Set([...pins.slice(0, 20).map(p => p.id), ...pins.filter(p => p.folder === docs).map(p => p.id), ...pins.filter(p => p.space === work).map(p => p.id)]);
        edits = [...pins.slice(0, 20).map(p => ({op: 'remove', type: 'pin', raw: p.id})), {op: 'remove', type: 'folder', raw: docs}, {op: 'remove', type: 'space', raw: work}];
        expected = new Set([...doomed, docs, work]);
        await noSession();
      } else {
        await damage();
      }
      const mark = (await trace()).length;
      await start();
      if (deleting) {
        // The browser deletes them itself (one line each, in this order), and is killed a second after the last (or at once), and started again.
        await writeFile(editsFile, edits.map(e => JSON.stringify(e)).join('\n') + '\n');
        const made = await until(async () => (await trace()).slice(mark).find(e => e.event === 'qa-edits'), 'the browser made the deletions', 1200);
        if (made.made !== edits.length) throw Error(`the browser made ${made.made} of ${edits.length} deletions`);
        if (damage === 'delete') await pause(1000);
        await kill(); await start();
      }
      // What the person deleted, by exact id: the ids of the record (Hub id: "<Profile>_<raw>") that are in the Trash now and were not at the baseline.
      const trashedNow = r => new Set([...r].filter(([id, n]) => n.trashed && !baselineRecord.get(id)?.trashed).map(([id]) => id));
      const isExpected = id => [...expected].some(raw => id.endsWith('_' + raw));
      const back = deleting ? await waited(async () => { const r = await recordOf(); return r && [...expected].every(raw => [...trashedNow(r)].some(id => id.endsWith('_' + raw))); }, 120000)
        : await waited(async () => summary(await readPrefs()) === seededSummary, 120000);
      await pause(back === null ? 5000 : Math.max(30000, 75000 - back * 1000));  // (a late send, trashing or move would show in this time)
      await stop();
      const error = (await trace()).slice(mark).filter(e => e.error).at(-1)?.error ?? '';
      const record = await recordOf();
      if (!record) { results.push({label: name, error: 'no record of the Hub'}); continue; }
      const now = countsOf(record);
      // Not the count but the set: what is in the Trash that the person did not delete (and, for a deleting row, what they deleted that is not).
      const trashed = [...trashedNow(record)].filter(id => !deleting || !isExpected(id)).length + (deleting ? [...expected].filter(raw => ![...trashedNow(record)].some(id => id.endsWith('_' + raw))).length : 0);
      const moved = [...baselineRecord].filter(([id, n]) => !n.trashed && record.has(id) && !record.get(id).trashed && record.get(id).parent !== n.parent).length;
      const doubled = Math.max(0, now.space - baseline.space + (deleting ? 1 : 0)) + Math.max(0, now.folder - baseline.folder + (deleting ? 1 : 0)) + Math.max(0, now.pin - baseline.pin + (deleting ? expected.size - 2 : 0)) + now.dup;
      results.push({label: name, trashed, moved, doubled, back, error});
      console.error(`${name}: the Hub was told ${JSON.stringify(now)}; prefs now ${summary(await readPrefs())}`);
    } catch (e) {
      results.push({label: name, error: String(e.message ?? e).slice(0, 120)});
      try { await kill(); } catch {}
    }
  }
} finally {
  try { await cdp?.send('Browser.close'); } catch {}
  child?.kill();
  await pause(2000);
  server.close(); server.closeAllConnections();
  if (flag('--keep') !== undefined || process.argv.includes('--keep')) console.error('kept ' + dir); else await rm(dir, {recursive: true, force: true}).catch(() => {});
}
const cell = (v, bad) => v === undefined || v === null ? '?' : bad(v) ? v + ' !' : String(v);
console.log('| row (the computer that hosts the Hub) | trashed on the Hub | moved | doubled | everything back (s, max 120) | error left |');
console.log('|---|---|---|---|---|---|');
for (const r of results) console.log(`| ${r.label} | ${cell(r.trashed, v => v !== 0)} | ${cell(r.moved, v => v !== 0)} | ${cell(r.doubled, v => v !== 0)} | ${r.back === null ? 'NOT BACK !' : cell(r.back, () => false)} | ${r.error ? r.error + ' !' : 'none'} |`);
// A row that did not hold (anything moved, trashed or made twice, not everything back, an error, or a row that could not be run) is a failed run, and the tool says so by its exit status.
process.exit(results.length === 0 /* (an empty selection is a failure) */ || results.some(r => r.error || r.trashed !== 0 || r.moved !== 0 || r.doubled !== 0 || r.back === null || r.back === undefined) ? 1 : 0);
