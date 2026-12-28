// Copyright 2026 Crescent Authors. MIT License.
// Windows only. Every Profile syncs, whatever windows are open (docs/plans/all-profiles-sync.md, section 10): two real browsers of one build, a Hub (A) and a PC that joined it (B), over 127.0.0.1, against a fixture
// accounts service on loopback, on throwaway data. What the macOS checks do with the headless dev Hub (chromium-all-profiles-qa.mjs, -risk-qa.mjs, chromium-account-launch-qa.mjs), which Windows cannot build.
// The library has two Profiles. After every case the two computers are compared, node by node, with what the case's changes should have left: anything removed, undone or made twice fails.
// The data folders are under a folder with spaces and letters outside ASCII (CRESCENT_QA_PLAIN_PATH=1: a plain one, to tell a fault of the path from another).
// A build that is not official: the switches this drives are compiled into no other. Each data folder is first started empty, so that the browser marks it as a test run's (sync_qa_folder.h): only then does
// its Hub listen on 127.0.0.1 alone, and Windows Firewall has nothing to ask. The browsers are headless (CRESCENT_QA_HEADED=1 shows their windows). TEMP is where the run's folder is made.
// A headless browser does not end with its last window, so that one check is made only with the windows shown (CRESCENT_QA_CLOSE=pages: the joined computer's window is closed through its pages).
// Usage: node tools/windows-all-profiles-qa.mjs <chrome.exe> [case,case]     The run's folder is left, to look at.
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {createHash, randomUUID} from 'node:crypto';
import {createWriteStream, existsSync} from 'node:fs';
import {cp, mkdtemp, mkdir, readFile, readdir, rename, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {tmpdir} from 'node:os';
import {basename, join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {connectCDP} from './chromium-cdp-client.mjs';
import {findTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';
import {savedSession} from './welcome-fake-accounts.mjs';
import {killTree, leftOver} from './windows-qa-processes.mjs';

if (process.platform !== 'win32' || !process.argv[2]) throw Error('Usage (Windows): node tools/windows-all-profiles-qa.mjs <chrome.exe> [case,case]');
const binary = await findTestBrowser(process.argv[2]);
const wanted = process.argv[3]?.split(',').filter(Boolean);
const headed = !!process.env.CRESCENT_QA_HEADED;
const run = await mkdtemp(join(tmpdir(), 'crescent-all-profiles-two-'));
const dir = join(run, process.env.CRESCENT_QA_PLAIN_PATH ? 'two-pcs' : 'Zoë’s two PCs ☂ ünï');
const at = (...parts) => join(dir, ...parts);
const DEFAULT = 'Default';
const kChoose = 3, kUpToDate = 6;  // mac_sync.h: View::Phase, as the joined computer's trace numbers it
const started = Date.now();
const say = text => console.log(`[${((Date.now() - started) / 1000).toFixed(0).padStart(4)} s] ${text}`);
const results = [];
const record = (what, ok, more = '') => { results.push({what, ok: !!ok}); say(`${ok ? 'OK  ' : 'FAIL'} ${what}${more ? ' (' + more + ')' : ''}`); };

// ---- the fixture accounts service: two accounts, each with its own Hub row, the roles told by the computer that asks (as personal-hub.ts does) ----
const person = (email, id, name, token) => ({email, id, name, token, password: 'synthetic-password-' + id});
const account = person('two-pcs@example.invalid', 'acct-two-pcs', 'Two PCs', 'sessionTokenTwoPcsQa1234567890');
const stranger = person('somebody-else@example.invalid', 'acct-somebody-else', 'Somebody Else', 'sessionTokenSomebodyElseQa12345');
const rowsOf = new Map([account, stranger].map(one => [one.id, {owner: null, relationship: randomUUID(), ready: false, initialized: false}]));
const linkAsks = [];
let origin = '', serviceFailure;
const server = createServer(async (req, res) => {
  const json = (body, status = 200) => { res.writeHead(status, {'Content-Type': 'application/json', 'Cache-Control': 'no-store'}); res.end(JSON.stringify(body)); };
  try {
    const path = new URL(req.url, origin).pathname, chunks = [];
    for await (const chunk of req) chunks.push(chunk);
    const body = chunks.length ? JSON.parse(Buffer.concat(chunks)) : {};
    const known = [account, stranger].find(one => req.headers.authorization === 'Bearer ' + one.token);
    const user = one => ({id: one.id, email: one.email, emailVerified: true, name: one.name});
    if (path.startsWith('/page')) { res.writeHead(200, {'Content-Type': 'text/html'}); return res.end(`<!doctype html><title>${path}</title>${path}`); }
    if (path === '/api/config') return json({providers: [], nativeOAuthLoopback: false});
    if (path === '/api/auth/sign-in/email') { const one = [account, stranger].find(one => one.email === body.email); return one ? json({token: one.token, user: user(one)}) : json({}, 401); }
    if (path === '/api/auth/get-session') return json(known ? {session: {id: 'qa'}, user: user(known)} : null);
    if (path === '/api/auth/sign-out') return json({success: true});
    if (path === '/api/hub-setup') {
      assert.ok(known, 'hub-setup with an unknown token');
      const row = rowsOf.get(known.id), hash = createHash('sha256').update(req.headers['crescent-installation'] ?? '').digest('hex');
      if (body.action === 'claim') row.owner ??= hash;
      else if (body.action === 'ready' && row.owner === hash) row.ready = true;
      else if (body.action === 'initialized' && row.owner === hash) row.initialized = row.ready = true;
      return json(!row.owner ? {role: 'none', initialized: false, ready: false, relationship: null}
        : {role: row.owner === hash ? 'host' : 'client', hosting: 'personal', relationship: row.relationship, ready: row.ready, initialized: row.initialized, canRelease: false});
    }
    if (path === '/api/link' && req.method === 'POST') { linkAsks.push(body.platform); return json({error: 'invalid_request'}, 400); }  // (a PC is given the code by the person)
    if (path === '/api/link') return json({requests: []});
    // (the page of a pin made on disk has the pin's own name: a page with another one names its pin anew when it is loaded, at any moment of a case)
    if (path.startsWith('/page/')) return res.writeHead(200, {'content-type': 'text/html'}).end('<!doctype html><title>Made here</title>');
    return json({}, 404);
  } catch (error) { serviceFailure = error; json({}, 500); }
});
await new Promise((ok, fail) => server.once('error', fail).listen(0, '127.0.0.1', ok));
origin = 'http://127.0.0.1:' + server.address().port;

// ---- the two computers ----
const computer = (name, role, folder) => {
  const data = at(folder), inside = file => join(data, 'Crescent Sync QA', file);
  return {name, role, data, downloads: at(folder + ' downloads'), config: at(folder + ' config'), since: 0, contexts: new Map(),
    trace: inside(role === 'hub' ? 'hub-trace.jsonl' : 'client-trace.jsonl'), edits: inside(role === 'hub' ? 'hub-edits.json' : 'client-edits.json'), state: inside('hub-state.json'), secrets: inside('hub-secrets.jsonl'),
    deletion: at(folder + ' deletion.jsonl')};
};
const a = computer('A (Hub)', 'hub', 'a data'), b = computer('B (joined)', 'joined', 'b data'), both = [a, b];
const other = c => c === a ? b : a;
const switches = c => ['--user-data-dir=' + c.data, '--use-mock-keychain', '--no-default-browser-check', '--disable-background-networking', '--disable-component-update', '--media-router=0',
  '--disable-features=SystemNotifications,MediaRouter,DialMediaRouteProvider',  // (looking for cast devices opens a listener, which the firewall asks about)
  '--no-proxy-server', '--crescent-safe-browsing-proxy=off', ONLY_LOCAL_HOSTS, '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--enable-logging=stderr',
  '--crescent-import-source-root=' + at('no other browsers'), '--crescent-accounts-origin=' + origin, ...(headed ? [] : ['--headless=new']),
  '--crescent-allow-welcome-tab',
  '--crescent-hub-move-qa',  // (nothing is moved here: with it a joined computer may go to a Hub on 127.0.0.1, sync_qa_run.h: SyncQaLoopbackMove)
  '--crescent-profile-deletion-qa=' + c.deletion,
  ...(c.role === 'hub' ? ['--crescent-phone-sync-qa', '--crescent-phone-sync-qa-secrets', '--crescent-phone-sync-qa-edits', '--crescent-phone-sync-qa-state', '--crescent-join-prompt-qa=allow']
    : ['--crescent-mac-sync-qa', '--crescent-mac-sync-qa-edits'])];

const lines = async file => (await readFile(file, 'utf8').catch(() => '')).split('\n').slice(0, -1).filter(Boolean).map(line => { try { return JSON.parse(line); } catch { return {}; } });  // (the last line may be half written)
const traced = async c => (await lines(c.trace)).slice(c.since);
const running = c => c.child && c.child.exitCode === null && c.child.signalCode === null;
async function until(look, why, ms = 120000, step = 300) {
  const deadline = Date.now() + ms;
  for (;;) {
    if (serviceFailure) throw serviceFailure;
    for (const c of both) if (c.child && !c.mayEnd && !running(c)) throw Error(`the browser of ${c.name} is gone (see ${at(basename(c.data) + ' output.txt')})`);
    const found = await look();
    if (found) return found;
    if (Date.now() > deadline) throw Error('Timed out: ' + (typeof why === 'function' ? await why() : why));
    await pause(step);
  }
}
const json = async (file, tries = 30) => { for (let i = 0; ; i++) { try { return JSON.parse(await readFile(file, 'utf8')); } catch (error) { if (i >= tries) throw error; await pause(100); } } };
const prefsFile = (c, folder) => join(c.data, folder, 'Preferences');
const localStateFile = c => join(c.data, 'Local State');
const change = async (file, edit) => { const value = await json(file); edit(value); await writeFile(file, JSON.stringify(value)); };

// Starts `c`. `open`: the Profiles Local State says were last open (they get their windows back); `only`: the one Profile the start names, which gets the only window.
async function start(c, {open, only, firstRun = false, urls = []} = {}) {
  if (open) await change(localStateFile(c), state => { state.profile ??= {}; state.profile.last_active_profiles = open; state.profile.last_used = open[0]; });
  await rm(join(c.data, 'DevToolsActivePort'), {force: true});
  await rm(c.state, {force: true});
  c.since = (await lines(c.trace)).length;  // (what the last run traced is not what this one has)
  c.contexts = new Map();
  c.mayEnd = false;
  const log = createWriteStream(at(basename(c.data) + ' output.txt'), {flags: 'a'});
  c.child = spawn(binary, [...switches(c), firstRun ? '--force-first-run' : '--no-first-run', ...(only ? ['--profile-directory=' + only] : []), ...urls], {stdio: ['ignore', 'pipe', 'pipe'], env: {...process.env, CRESCENT_CONFIG_DIR: c.config}});
  c.child.stdout.pipe(log, {end: false});
  c.child.stderr.pipe(log, {end: false});
  c.exited = new Promise(done => { c.child.once('exit', done); c.child.once('error', done); });
  const [port, path] = (await until(async () => { const text = await readFile(join(c.data, 'DevToolsActivePort'), 'utf8').catch(() => ''); return text.includes('\n') && text; }, `no DevTools of ${c.name}`, 60000)).trim().split('\n');
  c.cdp = await connectCDP(`ws://127.0.0.1:${Number(port)}${path.trim()}`);
}
const pages = async c => (await c.cdp.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page');
// Every quit must end the browser by itself and leave no process of it.
const notQuit = [];
async function ended(c, how, ms = 30000) {
  c.mayEnd = true;
  const gone = await Promise.race([c.exited.then(() => true), pause(ms).then(() => false)]);
  if (!gone) {
    notQuit.push(`${c.name}: still running ${ms / 1000} s after ${how}`);
    // What is still there, and whether it ends later.
    const left = await c.cdp.send('Target.getTargets', {filter: [{}]}).then(r => r.targetInfos.map(t => `${t.type} ${t.url.slice(0, 80)}`), error => [String(error)]);
    say(`     ${c.name} still has: ${left.join('; ') || 'no target'}`);
    const since = Date.now(), later = await Promise.race([c.exited.then(() => true), pause(150000).then(() => false)]);
    say(`     ${c.name} ${later ? `ended by itself ${Math.round((ms + Date.now() - since) / 1000)} s after ${how}` : `is still running ${(ms + 150000) / 1000} s after ${how}`}`);
  }
  c.cdp?.close();
  if (gone) {
    const left = await leftOver(c.data);
    if (left.length) notQuit.push(`${c.name}: ${left.length} processes left after ${how}`);
  }
  await killTree(c.child, c.data);  // (ends what is left of it; nothing when it ended by itself)
  c.child = undefined;
  return gone;
}
async function stop(c) {
  if (!c.child) return true;
  c.mayEnd = true;
  c.cdp.send('Browser.close').catch(() => {});
  return ended(c, 'it was asked to quit');
}
async function kill(c) {
  c.mayEnd = true;
  const child = c.child;
  c.cdp?.close();
  c.child = undefined;
  await killTree(child, c.data);
}

// ---- which Profile has which window ----
// The folder of the Profile of each browser context: chrome://version says its path. A tab of that context is sent there and back (the DevTools protocol makes a new tab only in the Profile used last).
// (A window that is still coming back may send that tab elsewhere again: it is asked until one says.)
async function folderOfContext(c, context) {
  for (const [folder, id] of c.contexts) if (id === context) return folder;
  const folder = await until(async () => {
    const target = (await pages(c)).find(t => t.browserContextId === context);
    if (!target) return false;
    try {
      const {sessionId} = await c.cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true});
      const value = async expression => (await c.cdp.send('Runtime.evaluate', {expression, returnByValue: true}, sessionId)).result.value;
      let path = '';
      try {
        await c.cdp.send('Page.navigate', {url: 'chrome://version/'}, sessionId);
        for (let i = 0; i < 20 && !path; i++, await pause(250)) path = await value("document.getElementById('profile_path')?.textContent || ''").catch(() => '');
        if (path) await c.cdp.send('Page.navigate', {url: target.url.startsWith('chrome://version') ? 'about:blank' : target.url || 'about:blank'}, sessionId).catch(() => {});
      } finally { await c.cdp.send('Target.detachFromTarget', {sessionId}).catch(() => {}); }
      return path && basename(path.trim());
    } catch { return false; }  // (the tab was closed meanwhile)
  }, `${c.name} did not say which Profile a window is of`, 45000, 1000);
  c.contexts.set(folder, context);
  return folder;
}
// (a context with no tab left has no window)
// The Profiles that have a window, by folder.
async function windowsOf(c) {
  const contexts = [...new Set((await pages(c)).map(t => t.browserContextId))], out = [];
  for (const context of contexts) out.push(await folderOfContext(c, context));
  return out.sort();
}
const hasWindows = (c, folders, ms = 60000) => until(async () => { const have = await windowsOf(c); return folders.every(f => have.includes(f)) && have; }, async () => `${c.name} has windows of ${await windowsOf(c)}, not of ${folders}`, ms, 1000);

// The last window of `folder` closed, as the person closes it.
async function closeWindows(c, folder) {
  assert.ok((await windowsOf(c)).includes(folder), `${c.name} has no window of ${folder}`);
  if (c.role === 'joined') {
    const seen = (await traced(c)).filter(e => e.event === 'qa-closed-windows').length;
    await ask(c, [{op: 'close-windows', profile: folder}]);
    const told = await until(async () => (await traced(c)).filter(e => e.event === 'qa-closed-windows')[seen], `${c.name} did not close the windows of ${folder}`, 30000);
    assert.ok(told.asked > 0 && told.count === told.asked, `${c.name} closed ${told.count} of ${told.asked} windows of ${folder}`);
  } else {
    const context = c.contexts.get(folder);
    const open = async () => (await pages(c)).filter(t => t.browserContextId === context);
    // (closing the last page may leave a blank one: closing that one closes the window)
    await until(async () => { const left = await open(); for (const t of left) await c.cdp.send('Target.closeTarget', {targetId: t.targetId}).catch(() => {}); return !left.length; }, `${c.name} did not close the windows of ${folder}`, 15000, 300);
  }
  await until(async () => !(await windowsOf(c)).includes(folder), `${c.name} still has a window of ${folder}`, 15000);
}
// The last window of the browser closed, and the browser with it: true when it ended by itself and left no process.
async function closeLast(c, folder, how) {
  assert.ok((await windowsOf(c)).includes(folder), `${c.name} has no window of ${folder}`);
  c.mayEnd = true;
  // (CRESCENT_QA_CLOSE=pages closes the joined computer's window through its pages too, not through its sync's test switch)
  if (c.role === 'joined' && process.env.CRESCENT_QA_CLOSE !== 'pages') await ask(c, [{op: 'close-windows', profile: folder}]);
  else {
    const context = c.contexts.get(folder);
    for (let i = 0; i < 20 && running(c); i++) {
      const mine = (await pages(c).catch(() => [])).filter(t => t.browserContextId === context);
      if (!mine.length) break;
      for (const t of mine) await c.cdp.send('Target.closeTarget', {targetId: t.targetId}).catch(() => {});
      await pause(300);
    }
  }
  return ended(c, how);
}
// The Profile opened again. The joined computer is asked as the Profiles menu asks. The Hub's computer has no such test switch: a window is made in the Profile while it is still loaded, else the browser is started again.
async function openWindow(c, folder) {
  if (c.role === 'joined') await ask(c, [{op: 'open-window', profile: folder}]);
  else {
    const context = c.contexts.get(folder);
    const made = context && await c.cdp.send('Target.createTarget', {url: 'about:blank', newWindow: true, browserContextId: context}).then(() => true, () => false);
    if (!made) { await stop(c); await start(c, {open: c.all}); }
  }
  await hasWindows(c, [folder]);
}

// ---- what each computer has ----
const nodesOf = async c => c.role === 'hub' ? (await json(c.state, 3).catch(() => undefined))?.nodes : (await traced(c)).filter(e => e.event === 'state').at(-1)?.nodes;
const rowOf = n => [n.type, n.parent, n.type === 'pin' ? n.url : n.name, n.type === 'pin' ? n.title : ''].join(' | ');
const tableOf = (nodes, skip = []) => new Map(nodes.filter(n => n.type !== 'profile' && !skip.some(p => n.id.startsWith(p))).map(n => [n.id, rowOf(n)]));
// What the two computers should have: id -> node, changed as each case changes the library.
let expected = new Map();
const note = edit => {
  if (edit.op === 'create') expected.set(edit.id, {id: edit.id, type: edit.type, parent: edit.parent, name: edit.name ?? '', url: edit.url ?? '', title: edit.title ?? ''});
  else if (edit.op === 'rename') expected.set(edit.id, {...expected.get(edit.id), ...(edit.type === 'pin' ? {title: edit.title} : {name: edit.name})});
  else if (edit.op === 'move') expected.set(edit.id, {...expected.get(edit.id), parent: edit.parent});
  else if (edit.op === 'remove') { const gone = [edit.id]; for (let i = 0; i < gone.length; i++) { for (const n of expected.values()) if (n.parent === gone[i]) gone.push(n.id); expected.delete(gone[i]); } }
};
const differences = (have, skip) => {
  const want = tableOf([...expected.values()], skip), got = tableOf(have, skip), out = [];
  for (const [id, row] of want) if (!got.has(id)) out.push('gone: ' + row); else if (got.get(id) !== row) out.push(`changed: ${row} -> ${got.get(id)}`);
  for (const [id, row] of got) if (!want.has(id)) out.push('new: ' + row);
  return out;
};
// Both computers come to have exactly what is expected, and stay so for `stay` ms (a loss that only a later look would send is still a loss).
async function agree(why, {sides = both, skip = [], ms = 180000, stay = 8000} = {}) {
  let last = '';
  const look = async () => {
    const out = [];
    for (const c of sides) { const nodes = await nodesOf(c); if (!nodes) return (last = `no library of ${c.name}`, false); const d = differences(nodes, skip); if (d.length) out.push(`${c.name}: ${d.slice(0, 6).join('; ')}${d.length > 6 ? ` and ${d.length - 6} more` : ''}`); }
    last = out.join('\n      ');
    return !out.length;
  };
  await until(look, () => `${why}\n      ${last}`, ms, 500);
  await pause(stay);
  assert.ok(await look(), `${why}, a while later\n      ${last}`);
}
// The observer has what `edits` made of the library (its windows are open).
const arrives = (c, why, ms = 90000, skip = []) => agree(why, {sides: [c], ms, stay: 0, skip});

const gone = async file => !existsSync(file);
async function ask(c, edits) {
  await until(() => gone(c.edits), `${c.name} did not take the last changes`);
  await writeFile(c.edits + '.tmp', JSON.stringify(edits));
  await rename(c.edits + '.tmp', c.edits);
}
// A change to the library made on `c`, whose Profile has a window; on a joined computer it is asked again until the browser says it made all of it.
async function make(c, edits) {
  for (let attempt = 0; ; attempt++) {
    const seen = (await traced(c)).filter(e => e.event === 'qa-edits').length;
    await ask(c, edits);
    if (c.role === 'hub') { await until(() => gone(c.edits), `${c.name} did not take the changes`); break; }
    const told = await until(async () => (await traced(c)).filter(e => e.event === 'qa-edits')[seen], `${c.name} did not make the change`, 90000);
    if (told.made >= edits.length) break;
    assert.ok(!told.made && attempt < 10, `${c.name} made ${told.made} of ${edits.length} changes`);
    await pause(2000);
  }
  for (const edit of edits) note(edit);
}

// ---- the library ----
let first = '', second = '', home = '', secondHome = '';
const newId = profile => `${profile}_${randomUUID()}`;
const space = (profile, name, id = newId(profile)) => ({op: 'create', type: 'space', id, parent: profile, profile, name});
const folder = (profile, parent, name, id = newId(profile)) => ({op: 'create', type: 'folder', id, parent, profile, name});
const pin = (profile, parent, path, title, id = newId(profile)) => ({op: 'create', type: 'pin', id, parent, profile, url: `https://example.com/${path}`, title});
const remove = (type, id, profile) => ({op: 'remove', type, id, profile});
const retitle = (type, id, profile, to) => ({op: 'rename', type, id, profile, ...(type === 'pin' ? {title: to} : {name: to})});
const move = (type, id, profile, parent) => ({op: 'move', type, id, profile, parent});
let serial = 0;
const mark = word => `${word}-${++serial}`;

// What a person does just before closing: `prepare` makes what is needed (on `c`), `edits` is the change, `onDisk` says it is in the Profile's preferences.
const KINDS = ['pin', 'rename', 'move', 'unpin', 'delete-folder', 'delete-space'];
async function prepared(c, kind, profile = second, at_ = secondHome) {
  const raw = id => id.slice(profile.length + 1);
  if (kind === 'pin') { const p = pin(profile, at_, mark('closing'), 'Pinned just before closing'); return {edits: [p], onDisk: prefs => JSON.stringify(prefs.kept_pins ?? []).includes(p.url)}; }
  if (kind === 'rename') { const s = space(profile, mark('to rename')); await make(c, [s]); const name = mark('renamed just before closing');
    return {edits: [retitle('space', s.id, profile, name)], onDisk: prefs => JSON.stringify(prefs.workspace_registry ?? {}).includes(name)}; }
  if (kind === 'move') { const f = folder(profile, at_, mark('target')), p = pin(profile, at_, mark('to-move'), 'To move'); await make(c, [f, p]); return {edits: [move('pin', p.id, profile, f.id)]}; }
  if (kind === 'unpin') { const p = pin(profile, at_, mark('to-unpin'), 'To unpin'); await make(c, [p]); return {edits: [remove('pin', p.id, profile)], onDisk: prefs => !JSON.stringify(prefs.kept_pins ?? []).includes(p.url)}; }
  if (kind === 'delete-folder') { const f = folder(profile, at_, mark('doomed folder')), p = pin(profile, f.id, mark('in-doomed-folder'), 'In a doomed folder'); await make(c, [f, p]);
    return {edits: [remove('folder', f.id, profile)], onDisk: prefs => !JSON.stringify(prefs.sidebar_folders ?? {}).includes(raw(f.id))}; }
  const s = space(profile, mark('doomed Space')), p = pin(profile, s.id, mark('in-doomed-space'), 'In a doomed Space'); await make(c, [s, p]);
  return {edits: [remove('space', s.id, profile)], onDisk: prefs => !JSON.stringify(prefs.workspace_registry ?? {}).includes(raw(s.id))};
}
const prefsOf = async (c, folderName) => (await json(prefsFile(c, folderName))).crescent ?? {};
const windowsAll = async () => { for (const c of both) await hasWindows(c, c.all); };
// Both running, each with a window of every Profile, and in step.
async function ready(why = 'the two computers differ before the case') {
  for (const c of both) {
    if (!c.child) await start(c, {open: c.all});
    const have = await windowsOf(c);
    for (const folderName of c.all) if (!have.includes(folderName)) await openWindow(c, folderName);
  }
  await windowsAll();
  await agree(why, {stay: 0});
}

// ---- Welcome ----
async function welcomePage(c) {
  const target = await until(async () => (await pages(c)).find(t => t.url === 'chrome://crescent-welcome/'), `${c.name} shows no Welcome window`);
  const {sessionId} = await c.cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true});
  const page = async expression => {
    const answer = await c.cdp.send('Runtime.evaluate', {expression, returnByValue: true, userGesture: true, awaitPromise: true}, sessionId);
    assert.ok(!answer.exceptionDetails, `Welcome of ${c.name} could not be driven: ${expression}`);
    return answer.result.value;
  };
  const on = (expression, why, ms) => until(() => page(expression), async () => `${why} on ${c.name}: ${await page("JSON.stringify({step: window.crescentWelcome?.step, setup: document.getElementById('setup-message')?.textContent, client: document.getElementById('client-message')?.textContent})")}`, ms);
  await on("window.crescentWelcome?.step === 1 && !document.getElementById('setup-signin').closest('[hidden]') && !document.getElementById('setup-email-fields').disabled", 'no sign-in form');
  await page(`(() => { document.getElementById('setup-email-address').value = ${JSON.stringify(account.email)}; document.getElementById('setup-password').value = ${JSON.stringify(account.password)}; document.getElementById('setup-email').requestSubmit(); })()`);
  return {page, on};
}
const onboarded = c => change(prefsFile(c, DEFAULT), prefs => { (prefs.crescent ??= {}).onboarding = {...prefs.crescent.onboarding, completed: true}; });
// The folder of the Profile that holds the Hub's Profile `id`.
async function folderHolding(c, id) {
  for (const entry of await readdir(c.data, {withFileTypes: true})) {
    if (!entry.isDirectory() || (entry.name !== DEFAULT && !/^Profile \d+$/.test(entry.name))) continue;
    const prefs = await json(prefsFile(c, entry.name), 3).catch(() => ({}));
    if (prefs.crescent?.profile_id === id) return entry.name;
  }
  return null;
}

async function setUp() {
  await mkdir(at('no other browsers'), {recursive: true});
  for (const c of both) {
    await mkdir(c.data, {recursive: true});
    await mkdir(c.downloads, {recursive: true});
    await start(c);  // (on nothing: the browser marks the folder)
    await until(() => existsSync(join(c.data, 'Crescent Sync QA', 'mark')), `${c.name} did not mark its data folder`, 60000);
    await stop(c);
    for (const file of [c.trace, c.secrets, c.state]) await rm(file, {force: true});
    await mkdir(join(c.data, DEFAULT), {recursive: true});
    await writeFile(prefsFile(c, DEFAULT), JSON.stringify({download: {default_directory: c.downloads, prompt_for_download: false},
      ...(c === a ? {crescent: {workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: 'Desk'}]}}} : {})}));
    c.all = [DEFAULT];
  }

  await start(a, {firstRun: true});
  let welcome = await welcomePage(a);
  await welcome.on('window.crescentWelcome?.step === 9', 'no Hub choices');
  await welcome.on("!!document.getElementById('plan-go-free') && !document.getElementById('plan-go-free').disabled", 'no Continue free button');
  await welcome.page("document.getElementById('devices-panel').hidden && document.getElementById('use-devices').click()");
  await welcome.page("document.getElementById('plan-go-free').click()");
  await welcome.on('window.crescentWelcome?.step === 10', 'no Recovery Kit step');
  await welcome.on("!document.getElementById('kit-save').disabled && !document.getElementById('kit-continue').disabled", 'no Recovery Kit');
  await welcome.page("document.getElementById('kit-continue').click()");
  await until(() => rowsOf.get(account.id).ready, 'the account service never heard that the Hub is ready');
  rowsOf.get(account.id).initialized = true;
  await pause(3000);
  await stop(a);
  await onboarded(a);
  await start(a);

  await start(b, {firstRun: true});
  welcome = await welcomePage(b);
  await welcome.on("(() => { const f = document.getElementById('pair-code'); return !!f && !f.hidden && !f.closest('[hidden]'); })()", 'Welcome never asked for the pairing code');
  const secrets = (await lines(a.secrets)).length;
  await ask(a, [{op: 'pair'}]);
  const code = await until(async () => (await lines(a.secrets)).slice(secrets).find(e => e.event === 'pairing-url')?.url, 'A made no pairing code');
  await welcome.page(`(() => { document.getElementById('pair-code-text').value = ${JSON.stringify(code)}; document.getElementById('pair-code').requestSubmit(); })()`);
  await until(async () => Object.keys((await json(localStateFile(b))).crescent?.account_replicas ?? {}).length, 'B saved no pairing');
  await b.cdp.send('Target.createTarget', {url: 'about:blank', newWindow: true});
  let chose = false;
  await until(async () => {
    const events = await traced(b);
    if (!chose && events.some(e => e.phase === kChoose)) { chose = true; await ask(b, [{op: 'choose', choice: 'merge'}]); }
    return events.some(e => e.phase === kUpToDate);
  }, 'B never was up to date with the Hub', 240000);
  assert.deepEqual(linkAsks, [], 'a PC asked the account to link it to the Hub');
  await stop(b);
  await onboarded(b);
  await start(b);

  // A library with two Profiles.
  const nodes = await until(async () => { const have = await nodesOf(a); return have?.some(n => n.type === 'space') && have; }, 'A never showed its Profile and Space');
  home = nodes.find(n => n.type === 'space').id;
  first = nodes.find(n => n.type === 'space').parent;
  await ask(a, [{op: 'new-profile'}]);
  const two = await until(async () => { const have = await nodesOf(a); return have?.filter(n => n.type === 'profile').length === 2 && have.some(n => n.type === 'space' && n.parent !== first) && have; }, 'A never had a second Profile with a Space');
  second = two.find(n => n.type === 'profile' && n.id !== first).id;
  secondHome = two.find(n => n.type === 'space' && n.parent === second).id;
  await until(async () => (await nodesOf(b))?.some(n => n.id === secondHome), 'the second Profile did not arrive at B', 240000);
  for (const c of both) {
    const folderName = await until(() => folderHolding(c, second), `${c.name} has no folder of the second Profile`);
    c.all = [DEFAULT, folderName];
    c.second = folderName;
    await hasWindows(c, c.all);
  }
  await pause(5000);
  expected = new Map((await nodesOf(a)).filter(n => n.type !== 'profile').map(n => [n.id, n]));
  const box = folder(second, secondHome, 'Recipes');
  await make(a, [pin(first, home, 'home', 'Home pin'), pin(first, 'fav:' + first, 'favorite', 'A Favorite'), folder(first, home, 'First folder'), box,
    pin(second, secondHome, 'second-a', 'Second A'), pin(second, box.id, 'recipe', 'A recipe'), pin(second, secondHome, 'second-b', 'Second B')]);
  await agree('the two computers differ after the library was made', {ms: 240000});
  say(`set up: ${expected.size} things in two Profiles; B's second Profile is "${b.second}"`);
}

// ---- the cases ----
// A change on `c`, the last window of its Profile closed a second later: the other computer has it with nobody opening the Profile again.
async function closeAfter(c, kind) {
  await ready();
  const v = await prepared(c, kind);
  await agree('the two computers differ before the change', {stay: 0});
  await make(c, v.edits);
  await pause(1000);
  await closeWindows(c, c.second);
  const t0 = Date.now();
  await arrives(other(c), `${kind} on ${c.name}: not on ${other(c).name} with the Profile closed`);
  const took = ((Date.now() - t0) / 1000).toFixed(1);
  await openWindow(c, c.second);
  await agree(`${kind} on ${c.name}: after the window came back`);
  record(`${kind} on ${c.name}, then the Profile's window closed: on ${other(c).name} with no window`, true, took + ' s');
}
// The same, then the browser quit at once, or killed. It is started again with a window of the first Profile only.
async function closeThenEnd(c, kind, how) {
  await ready();
  const v = await prepared(c, kind);
  await agree('the two computers differ before the change', {stay: 0});
  await make(c, v.edits);
  await pause(1000);
  await closeWindows(c, c.second);
  await pause(200);
  if (how === 'quit') await stop(c); else await kill(c);
  const onDisk = v.onDisk ? v.onDisk(await prefsOf(c, c.second)) : undefined;
  await start(c, {open: [DEFAULT], only: DEFAULT});
  assert.ok(onDisk !== false, `${kind} on ${c.name}: the change is not in the Profile's preferences after the browser was ${how === 'quit' ? 'quit' : 'killed'}`);
  await arrives(other(c), `${kind} on ${c.name}, ${how}: not on ${other(c).name} with no window of the Profile`, 120000);
  assert.ok(!(await windowsOf(c)).includes(c.second), 'the second Profile got a window by itself');
  await openWindow(c, c.second);
  await agree(`${kind} on ${c.name}, ${how}: after the window came back`);
  record(`${kind} on ${c.name}, window closed, browser ${how === 'quit' ? 'quit at once' : 'killed'}: on ${other(c).name} with no window`, true);
}
// The other computer changes a Profile while `c` has no window of it; then `c` opens it: nothing is undone, nothing doubled.
async function editedWhileClosed(c) {
  await ready();
  const d = other(c), made = [];
  for (const kind of ['rename', 'move', 'unpin', 'delete-folder', 'delete-space']) made.push(await prepared(d, kind));
  await agree('the two computers differ before the window is closed', {stay: 0});
  await make(c, [pin(second, secondHome, mark('just-before-closing'), 'Just before closing')]);
  await pause(1000);
  await closeWindows(c, c.second);
  await arrives(d, `what ${c.name} did before closing did not arrive`);
  await make(d, [...made.flatMap(v => v.edits), pin(second, secondHome, mark('while-closed'), 'Made while the other had no window')]);
  await pause(30000);
  await arrives(d, `${c.name} undid something while it had no window of the Profile`, 1000);
  await openWindow(c, c.second);
  await agree(`after ${c.name} opened the Profile`, {stay: 20000});
  record(`${d.name} changes a Profile that ${c.name} has no window of, then ${c.name} opens it: nothing undone or made twice`, true);
}
// A start with a window of the second Profile only: the account's Profile is loaded with no window.
async function secondOnly(c) {
  await ready();
  const d = other(c);
  await stop(c);
  await start(c, {open: [c.second], only: c.second});
  await until(async () => (await traced(c)).some(e => e.event === 'account-launch' && e.folder === DEFAULT), `${c.name} did not load the account's Profile with no window`, 60000);
  const theirs = pin(second, secondHome, mark('to-second-only'), 'Made on the other computer');
  await make(d, [theirs]);
  await until(async () => (await nodesOf(c))?.some(n => n.url === theirs.url), `${c.name} does not sync with the account's Profile loaded with no window`, 120000);
  const mine = pin(second, secondHome, mark('from-second-only'), 'Made with a window of the second Profile only');
  await make(c, [mine]);
  await until(async () => (await nodesOf(d))?.some(n => n.url === mine.url), `what ${c.name} did did not reach ${d.name}`, 120000);
  const windows = await windowsOf(c);
  const active = async () => (await json(localStateFile(c))).profile?.last_active_profiles ?? [];
  const meanwhile = await active();
  record(`${c.name} started with a window of the second Profile only: syncs both ways, no window of the account's Profile is made`, windows.join() === c.second, windows.join());
  record('... and the last-active Profiles stay as they were', !meanwhile.includes(DEFAULT), JSON.stringify(meanwhile));
  // The last window closes: that ends the browser. A headless one stays, whatever is loaded, so this is judged only with the windows shown (CRESCENT_QA_HEADED=1).
  if (headed) {
    const byItself = await closeLast(c, c.second, 'its last window closed, the account\'s Profile being loaded with no window');
    record(`... and closing that last window ends ${c.name}'s browser, leaving no process`, byItself);
    record('... with the last-active Profiles still without the account\'s', !(await active()).includes(DEFAULT), JSON.stringify(await active()));
    if (!byItself) {  // (whether a browser with no Profile loaded without a window ends that way at all)
      await start(c, {open: [DEFAULT], only: DEFAULT});
      await hasWindows(c, [DEFAULT]);
      await pause(10000);
      say(`     control: with a window of the first Profile only, closing it ends the browser: ${await closeLast(c, DEFAULT, 'its last window closed (control)')}`);
    }
  } else {
    await stop(c);
    record('... with the last-active Profiles still without the account\'s after it quit', !(await active()).includes(DEFAULT), JSON.stringify(await active()));
  }
  await start(c, {open: c.all});
  await agree('after the browser was started again');
}

// Sync's own folder of `c`, and two of its files as they are.
async function syncDir(c) {
  for (const entry of await readdir(c.data, {withFileTypes: true})) if (entry.isDirectory() && (await readdir(join(c.data, entry.name))).includes('published.json')) return join(c.data, entry.name);
  throw Error(`${c.name} has no published.json`);
}
const OWN = ['ids.json', 'published.json'];
// ids.json and published.json of `c` lost, or from before the changes of both computers: nothing is removed anywhere, and the Profile settles when it is opened.
async function damagedFiles(c, what, which) {
  await ready();
  const d = other(c);
  await stop(c);
  const sync = await syncDir(c);
  const yesterday = new Map();
  for (const name of which) yesterday.set(name, await readFile(join(sync, name)).catch(() => null));
  await start(c, {open: c.all});
  await hasWindows(c, c.all);
  const v = await prepared(c, 'rename');
  await make(c, [...v.edits, pin(second, secondHome, mark('of-today'), 'Of today'), pin(first, home, mark('of-today-first'), 'Of today, first Profile')]);
  const doomed = pin(second, secondHome, mark('removed-today'), 'Removed today');
  await make(c, [doomed]);
  await make(d, [pin(second, secondHome, mark('of-today-other'), 'Of today, the other computer')]);
  await agree('the two computers differ before the files are touched');
  await make(c, [remove('pin', doomed.id, second)]);
  await agree('the removal did not arrive');
  await pause(5000);
  await stop(c);
  for (const name of which) {
    const file = join(sync, name), old = what === 'old' ? yesterday.get(name) : null;
    if (old) await writeFile(file, old); else await rm(file, {force: true});
  }
  await start(c, {open: [DEFAULT], only: DEFAULT});
  await pause(45000);
  await arrives(d, `${which} of ${c.name} ${what}: with no window of the second Profile, ${d.name} lost or gained something`, 30000);
  await openWindow(c, c.second);
  await agree(`${which} of ${c.name} ${what}, after the Profile was opened`, {stay: 20000, ms: 240000});
  await stop(c);
  await start(c, {open: c.all});
  await agree(`${which} of ${c.name} ${what}, after one more start`);
  record(`${which.join(' and ')} of ${c.name} ${what === 'old' ? 'from before today' : 'lost'}: nothing removed, undone or made twice on either computer`, true);
}

// A file held open by another program with no sharing at all, until release().
const held = [];
async function hold(file) {
  const child = spawn('powershell', ['-NoProfile', '-NonInteractive', '-Command',
    "$f = [IO.File]::Open($env:QA_HELD, 'Open', 'Read', 'None'); [Console]::Out.WriteLine('held'); [Console]::In.ReadLine() | Out-Null; $f.Close()"], {env: {...process.env, QA_HELD: file}, stdio: ['pipe', 'pipe', 'inherit'], windowsHide: true});
  const exited = new Promise(done => child.once('exit', done));
  await new Promise((done, fail) => { child.stdout.on('data', data => { if (String(data).includes('held')) done(); }); child.once('exit', () => fail(Error('could not hold ' + file))); });
  let released = false;
  const release = async () => { if (released) return; released = true; child.stdin.end('\n'); await exited; };
  held.push(release);
  return release;
}
// A file of a Profile with no window, or of sync's own, held by another program while the browser starts: nothing is removed, and sync goes on when it is let go.
async function lockedFile(c, what) {
  await ready();
  const d = other(c);
  await make(c, [pin(second, secondHome, mark('before-the-lock'), 'Before the lock')]);
  await agree('the two computers differ before a file is held');
  await stop(c);
  const file = what === 'Preferences' ? prefsFile(c, c.second) : join(await syncDir(c), what);
  if (!existsSync(file)) { record(`${what} of ${c.name} held: there is no such file here, not covered`, true); await start(c, {open: c.all}); return; }
  const release = await hold(file);
  await start(c, {open: [DEFAULT], only: DEFAULT});
  await make(d, [pin(second, secondHome, mark('while-held'), 'While a file was held'), pin(first, home, mark('while-held-first'), 'While a file was held, first Profile')]);
  await pause(40000);
  await arrives(d, `${what} of ${c.name} held: ${d.name} lost or gained something`, 30000);
  await release();
  await pause(5000);
  await openWindow(c, c.second);
  await agree(`${what} of ${c.name} held and let go`, {stay: 15000, ms: 240000});
  record(`${what} of ${c.name} held by another program while it started: nothing removed or made twice, and it syncs afterwards`, true);
}

// A Space moved to the other Profile on `d` while `c` has no window of the Profile it leaves.
// A Space moved to another Profile stays under the old Profile on the other computer: a fault known on main too (GitHub issue #192). So that it is in the same
// Profile on both is not asked here. What must hold in spite of it: no pin, folder or Space is lost or made twice on either computer, and other changes sync.
async function spaceMoved(d) {
  await ready();
  const c = other(d);
  const s = space(second, mark('moving Space')), p = pin(second, s.id, mark('in-moving-space'), 'In a Space that moves');
  const f = folder(second, s.id, mark('folder in moving Space')), q = pin(second, f.id, mark('in-moving-folder'), 'In its folder');
  await make(d, [s, p, f, q]);
  await agree('the two computers differ before the Space moves');
  await closeWindows(c, c.second);
  // The Space, its folder and its pins have ids of the Profile they are in: they are looked for by what they are called.
  const once = async side => {
    const nodes = await nodesOf(side) ?? [];
    const [spaces, folders, pins, inside] = [n => n.type === 'space' && n.name === s.name, n => n.type === 'folder' && n.name === f.name, n => n.url === p.url, n => n.url === q.url].map(is => nodes.filter(is));
    return [spaces, folders, pins, inside].every(found => found.length === 1) && folders[0].parent === spaces[0].id && pins[0].parent === spaces[0].id && inside[0].parent === folders[0].id &&
      {all: [spaces[0], pins[0], folders[0], inside[0]]};
  };
  const inProfile = async (side, profile) => { const there = await once(side); return there && there.all[0].parent === profile && there; };
  await ask(d, [{op: 'move-space', id: s.id, profile: second, to: first}]);
  const there = await until(() => inProfile(d, first), `${d.name} did not move the Space`, 90000);
  await pause(20000);
  await openWindow(c, c.second);
  await pause(30000);
  // Other changes, both ways, while the two hold the Space in different places. The moved things are left out of the comparison of the rest.
  const moved = [s, p, f, q].map(e => e.id).concat(there.all.map(n => n.id));
  for (const [from, to] of [[d, c], [c, d]]) {
    const later = pin(first, home, mark('after-space-moved'), `From ${from.name} after a Space moved`);
    await ask(from, [later]);
    note(later);
    await arrives(to, `a pin made on ${from.name} after the Space moved did not arrive`, 120000, moved);
  }
  await agree(`something else was lost or made twice after a Space moved on ${d.name}`, {skip: moved, stay: 20000});
  record(`a Space moved to another Profile on ${d.name}: everything else is on both computers once, and changes still sync both ways`, true);
  record(`a Space moved to another Profile on ${d.name}: it, its folder and its pins are once on ${d.name}, and the move is not undone`, Boolean(await inProfile(d, first)));
  record(`a Space moved to another Profile on ${d.name}: it, its folder and its pins are once on ${c.name}`, Boolean(await once(c)));
  // Moved back, to where the other computer has it, so that the cases after this one compare everything again.
  await ask(d, [{op: 'move-space', id: there.all[0].id, profile: first, to: second}]);
  const back = await until(() => inProfile(d, second), `${d.name} did not move the Space back`, 90000);
  for (const e of [s, p, f, q]) expected.delete(e.id);
  for (const n of back.all) expected.set(n.id, n);
  await agree(`a Space moved on ${d.name} to another Profile and back`, {stay: 20000, ms: 180000});
  record(`a Space moved to another Profile and back on ${d.name}: the two computers agree, nothing lost or made twice`, true);
}

// What Settings says of B's second Profile.
const lineOfSecond = async () => (await traced(b)).filter(e => e.event === 'profiles').at(-1)?.lines.find(l => l.folder === b.second);
// Signed in to one account: B's second Profile gets the session of the first one.
async function oneAccount() {
  await ready();
  await stop(b);
  const session = join(b.data, DEFAULT, 'Crescent Cloud', 'session-local');
  assert.ok(existsSync(session), 'B has no saved session in its first Profile');
  await mkdir(join(b.data, b.second, 'Crescent Cloud'), {recursive: true});
  await cp(session, join(b.data, b.second, 'Crescent Cloud', 'session-local'));
  await change(localStateFile(b), state => { (state.crescent ??= {}).profile_accounts = {...state.crescent.profile_accounts, [b.second]: account.id}; });
  await start(b, {open: b.all});
  await hasWindows(b, b.all);
  await make(a, [pin(second, secondHome, mark('one-account-a'), 'Two Profiles, one account, A')]);
  await agree('B with two Profiles on one account does not get what A does', {stay: 0});
  await make(b, [pin(second, secondHome, mark('one-account-b'), 'Two Profiles, one account, B'), pin(first, home, mark('one-account-b-first'), 'Two Profiles, one account, B first')]);
  await agree('what B does with two Profiles on one account does not arrive', {stay: 20000});
  record('two Profiles of B signed in to one account: both sync, nothing made twice', true);
  await stop(b);
  await rm(join(b.data, b.second, 'Crescent Cloud'), {recursive: true, force: true});
  await change(localStateFile(b), state => { delete state.crescent.profile_accounts?.[b.second]; });
  await start(b, {open: b.all});
  await hasWindows(b, b.all);
  await agree('after the second Profile\'s session was taken away again', {stay: 20000, ms: 240000});
  record('... and with the second Profile signed out again B is in step, with nothing removed', true);
}
// What a page's address is nowhere in B's saved pins.
const notHere = async url => { for (const folderName of b.all) if (JSON.stringify((await prefsOf(b, folderName)).kept_pins ?? []).includes(url)) return false; return true; };
// A pin written into a closed Profile's saved list, as chromium-all-profiles-risk-qa.mjs does it: the browser makes it a pin when it starts.
const pinOnDisk = (c, folderName, url) => change(prefsFile(c, folderName), prefs => {
  prefs.crescent.kept_pins = [...(prefs.crescent.kept_pins ?? []), {id: randomUUID(), url, title: 'Made here', space: prefs.crescent.workspace_registry.spaces[0].id}];
});
// B's second Profile is signed in to another account: a joined computer then syncs nothing until one signs out, and that Profile's link has ended (section 10).
// A joined computer's Welcome shows no sign-in form in a second Profile, so the session is made by a throwaway browser and put there while B is closed, as
// chromium-all-profiles-risk-qa.mjs does (the throwaway has B's Local State key, which seals a session on Windows).
async function twoAccounts() {
  await ready();
  await stop(b);
  const otherData = await mkdtemp(at('other-'));
  await writeFile(join(otherData, 'Local State'), JSON.stringify({os_crypt: (await json(localStateFile(b))).os_crypt}));
  const saved = await savedSession(binary, otherData, {origin, account: stranger}, [ONLY_LOCAL_HOSTS, '--no-proxy-server', '--crescent-safe-browsing-proxy=off']);
  await mkdir(join(b.data, b.second, 'Crescent Cloud'), {recursive: true});
  await cp(saved, join(b.data, b.second, 'Crescent Cloud', basename(saved)));
  await change(localStateFile(b), state => { state.crescent.profile_accounts = {...state.crescent.profile_accounts, [b.second]: stranger.id}; });
  await start(b, {open: b.all});
  await hasWindows(b, b.all);
  await pause(20000);
  const fromA = pin(second, secondHome, mark('two-accounts-from-a'), 'While B is on two accounts');
  const fromAFirst = pin(first, home, mark('two-accounts-from-a-first'), 'While B is on two accounts, first Profile');
  await make(a, [fromA, fromAFirst]);
  const mine = origin + '/page/' + mark('b-first-on-two-accounts'), theirs = origin + '/page/' + mark('b-second-on-two-accounts');
  const onA = async url => (await nodesOf(a)).some(n => n.url === url);
  await pause(45000);
  record('two different accounts on B: nothing arrives', await notHere(fromA.url) && await notHere(fromAFirst.url));
  await stop(b);
  await pinOnDisk(b, DEFAULT, mine);
  await pinOnDisk(b, b.second, theirs);
  const nothingMoves = async () => await notHere(fromA.url) && await notHere(fromAFirst.url) && !await onA(mine) && !await onA(theirs);
  await start(b, {open: b.all});
  await hasWindows(b, b.all);
  await pause(60000);
  record('... nor after B started again with both signed in, and nothing B pinned meanwhile is sent', await nothingMoves());
  await stop(b);
  await rm(join(b.data, b.second, 'Crescent Cloud'), {recursive: true, force: true});
  await change(localStateFile(b), state => { delete state.crescent.profile_accounts?.[b.second]; });
  await start(b, {open: b.all});
  await hasWindows(b, b.all);
  await until(async () => await onA(mine) && !await notHere(fromAFirst.url), 'B did not go on after the other account signed out', 240000);
  record('... signed out again, what waited in the first Profile arrives, both ways', true);
  // (Add is offered once the Hub's list of Profiles has come: the line is read until it is there, and judged as it stands if it never is)
  await until(async () => (await lineOfSecond())?.add, 'no Add', 90000).catch(() => {});
  await pause(60000);
  const line = await lineOfSecond();
  record('... and what the second Profile made under the other account is not sent after it signed out', !await onA(theirs), JSON.stringify(line));
  record('... Settings shows the second Profile as only on this computer, with Add', line?.summary === 'Only on this computer' && line.add === true, JSON.stringify(line));
  if (line?.add) await ask(b, [{op: 'add-profile-back', profile: b.second}]);
  await pause(60000);
  // Whatever was made on either computer is on both, once: the two are compared with each other.
  expected = new Map((await nodesOf(a)).filter(n => n.type !== 'profile').map(n => [n.id, n]));
  await agree('after the second account signed out', {stay: 20000, ms: 240000});
  const all = [...expected.values()];
  record('... and what each Profile pinned meanwhile is still on B', JSON.stringify((await prefsOf(b, DEFAULT)).kept_pins).includes(mine) && JSON.stringify((await prefsOf(b, b.second)).kept_pins).includes(theirs));
  record('... and both computers are in step, with nothing removed or made twice', [fromA.url, fromAFirst.url, mine, ...(line?.add || await onA(theirs) ? [theirs] : [])].every(url => all.filter(n => n.url === url).length === 1));
}

// A third Profile of B is signed in to another account, which stops sync there. It is deleted in Settings while B shows only its second Profile, so that nothing else can have loaded the
// Profile of the account that stays: sync goes on in the same run, and keeps on after a start.
async function otherAccountDeleted() {
  await ready();
  const known = new Set((await nodesOf(a)).filter(n => n.type === 'profile').map(n => n.id));
  await ask(a, [{op: 'new-profile'}]);
  const three = await until(async () => { const have = await nodesOf(a); const p = have?.find(n => n.type === 'profile' && !known.has(n.id)); return p && have.some(n => n.type === 'space' && n.parent === p.id) && {id: p.id, space: have.find(n => n.type === 'space' && n.parent === p.id)}; }, 'A made no third Profile');
  expected.set(three.space.id, three.space);
  await agree('the third Profile did not arrive at B', {ms: 240000});
  const onB = await until(() => folderHolding(b, three.id), 'B has no folder of the third Profile'), skip = [three.id];
  await stop(b);
  const otherData = await mkdtemp(at('other-'));
  await writeFile(join(otherData, 'Local State'), JSON.stringify({os_crypt: (await json(localStateFile(b))).os_crypt}));
  const saved = await savedSession(binary, otherData, {origin, account: stranger}, [ONLY_LOCAL_HOSTS, '--no-proxy-server', '--crescent-safe-browsing-proxy=off']);
  await mkdir(join(b.data, onB, 'Crescent Cloud'), {recursive: true});
  await cp(saved, join(b.data, onB, 'Crescent Cloud', basename(saved)));
  await change(localStateFile(b), state => { state.crescent.profile_accounts = {...state.crescent.profile_accounts, [onB]: stranger.id}; });
  const mine = origin + '/page/' + mark('b-while-a-third-has-another-account'), onA = async url => (await nodesOf(a)).some(n => n.url === url);
  await pinOnDisk(b, b.second, mine);
  await start(b, {open: [b.second]});
  await hasWindows(b, [b.second]);
  const fromA = pin(second, secondHome, mark('while-a-third-has-another-account'), 'While a third Profile of B has another account');
  await make(a, [fromA]);
  await pause(45000);
  record('a third Profile of B with another account: nothing arrives, either way', await notHere(fromA.url) && !await onA(mine));
  await writeFile(b.deletion, JSON.stringify({folder: onB, how: 'settings'}) + '\n');
  const from = Date.now();
  await until(async () => await onA(mine) && !await notHere(fromA.url), 'B did not go on after the Profile with the other account was deleted', 120000);
  record('... that Profile deleted in Settings, with no window of the account\'s own Profile: sync goes on in the same run, both ways', true, `${Math.round((Date.now() - from) / 1000)} s`);
  const {profile_accounts: now, profile_accounts_since_link: since} = (await json(localStateFile(b))).crescent;
  record('... and nothing is left of which accounts it had', !now?.[onB] && !since?.[onB], JSON.stringify([now, since]));
  expected = new Map((await nodesOf(a)).filter(n => n.type !== 'profile' && !n.id.startsWith(three.id)).map(n => [n.id, n]));
  await stop(b);
  await start(b, {open: b.all});
  await hasWindows(b, b.all);
  await make(a, [pin(first, home, mark('after-the-other-account-was-deleted'), 'After the other account was deleted')]);
  await agree('after the Profile with the other account was deleted', {skip, stay: 20000});
  // (that Profile no longer synced, so its deletion was B's alone)
  record('... after a start both computers are in step, and A keeps the Profile that B deleted', (await nodesOf(a)).some(n => n.id === three.id));
  // The next case starts from two Profiles.
  await writeFile(a.deletion, JSON.stringify({folder: await folderHolding(a, three.id), how: 'dialog'}) + '\n');
  await until(async () => !(await nodesOf(a))?.some(n => n.id === three.id), 'A did not delete the third Profile', 90000);
  await agree('after A deleted the third Profile too', {stay: 8000});
}

// A third Profile, deleted on the Hub's computer while B has no window of it: the other two keep everything.
async function profileDeleted() {
  await ready();
  const known = new Set((await nodesOf(a)).filter(n => n.type === 'profile').map(n => n.id));
  await ask(a, [{op: 'new-profile'}]);
  const three = await until(async () => { const have = await nodesOf(a); const p = have?.find(n => n.type === 'profile' && !known.has(n.id)); return p && have.some(n => n.type === 'space' && n.parent === p.id) && {id: p.id, space: have.find(n => n.type === 'space' && n.parent === p.id)}; }, 'A made no third Profile');
  expected.set(three.space.id, three.space);
  await make(a, [pin(three.id, three.space.id, mark('in-third'), 'In the third Profile')]);
  await agree('the third Profile did not arrive at B', {ms: 240000});
  const onA = await until(() => folderHolding(a, three.id), 'A has no folder of the third Profile'), onB = await until(() => folderHolding(b, three.id), 'B has no folder of the third Profile');
  await closeWindows(b, onB);
  await writeFile(a.deletion, JSON.stringify({folder: onA, how: 'dialog'}) + '\n');
  await until(async () => !(await nodesOf(a))?.some(n => n.id === three.id), 'A did not delete the Profile', 90000);
  for (const [id, n] of expected) if (id.startsWith(three.id)) expected.delete(id);
  const skip = [three.id];
  await pause(20000);
  await make(a, [pin(second, secondHome, mark('after-profile-deleted'), 'After a Profile was deleted')]);
  await agree('after a Profile was deleted on A', {skip, stay: 20000});
  const left = (await nodesOf(b)).filter(n => n.id.startsWith(three.id) && n.type !== 'profile').length;
  record('a Profile deleted on the Hub\'s computer while B had no window of it: the other two keep everything, on both', true, `B's copy of it: ${existsSync(join(b.data, onB)) ? 'still a Profile' : 'gone'}, ${left} of its things in its windows`);
}

const cases = {
  ...Object.fromEntries(KINDS.flatMap(kind => both.map(c => [`close:${c.role}:${kind}`, () => closeAfter(c, kind)]))),
  ...Object.fromEntries(['quit', 'kill'].flatMap(how => KINDS.flatMap(kind => both.map(c => [`${how}:${c.role}:${kind}`, () => closeThenEnd(c, kind, how)])))),
  'edited-while-closed:joined': () => editedWhileClosed(b),
  'edited-while-closed:hub': () => editedWhileClosed(a),
  'second-only:joined': () => secondOnly(b),
  'second-only:hub': () => secondOnly(a),
  'lost:joined': () => damagedFiles(b, 'lost', OWN),
  'lost:hub': () => damagedFiles(a, 'lost', OWN),
  'old:joined': () => damagedFiles(b, 'old', OWN),
  'old:hub': () => damagedFiles(a, 'old', OWN),
  'lost-ids:joined': () => damagedFiles(b, 'lost', ['ids.json']),
  'old-record:joined': () => damagedFiles(b, 'old', ['published.json']),
  'locked:joined:Preferences': () => lockedFile(b, 'Preferences'),
  'locked:hub:Preferences': () => lockedFile(a, 'Preferences'),
  'locked:joined:ids.json': () => lockedFile(b, 'ids.json'),
  'locked:hub:ids.json': () => lockedFile(a, 'ids.json'),
  'locked:joined:removals.json': () => lockedFile(b, 'removals.json'),
  'locked:hub:removals.json': () => lockedFile(a, 'removals.json'),
  'space-moved:hub': () => spaceMoved(a),
  'space-moved:joined': () => spaceMoved(b),
  'profile-deleted': profileDeleted,
  'two-profiles:one-account': oneAccount,
  'two-profiles:other-account-deleted': otherAccountDeleted,
  'two-profiles:two-accounts': twoAccounts,  // (last: what it leaves behind after a failure stops sync)
};
// (a name may be given up to any colon: "close" runs every close case)
const chosen = Object.keys(cases).filter(name => !wanted || wanted.some(w => name === w || name.startsWith(w + ':')));
for (const w of wanted ?? []) assert.ok(chosen.some(name => name === w || name.startsWith(w + ':')), `no case "${w}": ${Object.keys(cases).join(', ')}`);

console.log('Run folder: ' + dir);
let closing;
const close = () => closing ??= (async () => { for (const release of held) await release().catch(() => {}); for (const c of both) await stop(c).catch(() => {}); })();
for (const signal of ['SIGINT', 'SIGTERM', 'SIGBREAK']) process.on(signal, () => close().finally(() => process.exit(130)));
try {
  await setUp();
  for (const name of chosen) {
    say('---- ' + name);
    try { await cases[name](); } catch (error) {
      record(`${name} ran to its end`, false, String(error.message ?? error).slice(0, 1500));
      for (const c of both) {
        const events = (await traced(c).catch(() => [])).filter(e => !['state', 'look'].includes(e.event));
        console.log(`     last events of ${c.name}:\n       ${events.slice(-8).map(e => JSON.stringify(e).slice(0, 400)).join('\n       ')}`);
      }
      // The next case starts from what the Hub has now, both computers started again.
      for (const release of held.splice(0)) await release().catch(() => {});
      for (const c of both) await stop(c).catch(() => {});
      await rm(join(b.data, b.second, 'Crescent Cloud'), {recursive: true, force: true});  // (a case that leaves B signed in twice must not stop the next one)
      await change(localStateFile(b), state => { delete state.crescent?.profile_accounts?.[b.second]; });
      for (const c of both) await start(c, {open: c.all});
      for (const c of both) await hasWindows(c, c.all);
      await pause(30000);
      if ((await lineOfSecond())?.add) {  // (a case that ended its link)
        await ask(b, [{op: 'add-profile-back', profile: b.second}]);
        await pause(60000);
      }
      expected = new Map((await nodesOf(a)).filter(n => n.type !== 'profile').map(n => [n.id, n]));
      await agree('the two computers no longer come into step', {ms: 240000});
    }
  }
} catch (error) {
  record('the run went to its end', false, String(error.message ?? error).slice(0, 1500));
} finally {
  await close();
  record('every quit and last window closed ended the browser by itself and left no process of it', !notQuit.length, notQuit.join('; '));
  server.close(); server.closeAllConnections();
  console.log(`\n${results.filter(r => r.ok).length} of ${results.length} checks passed; data in ${dir}`);
  process.exit(results.every(r => r.ok) ? 0 : 1);
}
