// Copyright 2026 Crescent Authors. MIT License.
// macOS and Windows. The computer that HOSTS the Hub, with a second Profile that has no window (docs/plans/all-profiles-sync.md, section 9): the real browser against a fixture accounts service on loopback, on throwaway data.
// Set up as a Hub (Welcome, Free plan) with two Profiles; then: a Profile never opened in a run is told as it is; changes found only on its disk are told and nothing it lacks is removed; its files are not
// rewritten; a deletion made just before its last window closes is on the Hub at once; a page put in a folder that is in the Hub's Trash goes to a live place; Settings says Synced only when it is; and a Profile
// that was signed in to another account is no longer this Hub's until the person adds it.
// Usage: node tools/chromium-all-profiles-hub-qa.mjs <browser binary>
// Windows: a build that is not official. The data folder is first started empty, so that the browser marks it as a test run's (sync_qa_folder.h): only then does its Hub listen on 127.0.0.1 alone, and Windows
// Firewall has nothing to ask. A test run's trace goes to "Crescent Sync QA" inside the data folder. TEMP is where the data folders are made.
import {spawn} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {createServer} from 'node:http';
import {existsSync} from 'node:fs';
import {cp, mkdtemp, mkdir, readFile, readdir, rename, rm, writeFile} from 'node:fs/promises';
import {homedir, tmpdir} from 'node:os';
import {basename, join} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {findTestBrowser, ONLY_LOCAL_HOSTS} from './chromium-test-process.mjs';
import {killTree, leftOver} from './windows-qa-processes.mjs';
import {connectCDP} from './chromium-cdp-client.mjs';
import {savedSession, sessionName, startFakeAccounts} from './welcome-fake-accounts.mjs';

const windows = process.platform === 'win32';
if ((process.platform !== 'darwin' && !windows) || !process.argv[2]) throw Error('Run on macOS or Windows with a browser binary.');
const binary = await findTestBrowser(process.argv[2]);
const account = {email: 'host-matrix@example.invalid', token: 'sessionTokenHostMatrix1234567', id: 'acct-host-matrix', name: 'Host Matrix'};
let signingIn = null;  // (Windows, check 8: the other account, while its sign-in is made)
const hub = {role: 'none', initialized: false, ready: false, relationship: randomUUID(), hosting: 'personal'};
const server = createServer(async (q, s) => {
  const json = (b, c = 200) => { s.writeHead(c, {'Content-Type': 'application/json', 'Cache-Control': 'no-store'}); s.end(JSON.stringify(b)); };
  const path = new URL(q.url, 'http://x').pathname; const ch = []; for await (const c of q) ch.push(c); const b = ch.length ? JSON.parse(Buffer.concat(ch)) : {};
  if (path.startsWith('/page')) { s.writeHead(200, {'Content-Type': 'text/html'}); return s.end(`<title>Page ${path.slice(5)}</title>${path}`); }
  if (path === '/api/config') return json({providers: [], nativeOAuthLoopback: false});
  // Windows: the other account of check 8 signs in here too. A saved session says at which accounts service it was made, and this build takes no other's (cloud_session_store.cc: SessionBelongsTo).
  if (signingIn && b.email === signingIn.email) return json({token: signingIn.token, user: {id: signingIn.id, email: signingIn.email, emailVerified: true, name: signingIn.name}});
  if (signingIn && q.headers.authorization === 'Bearer ' + signingIn.token && path === '/api/auth/get-session') return json({session: {id: 'qa'}, user: {id: signingIn.id, name: signingIn.name, email: signingIn.email, emailVerified: true}});
  if (path === '/api/auth/sign-in/email') return json({token: account.token, user: {id: account.id, email: account.email, emailVerified: true, name: account.name}});
  if (q.headers.authorization && q.headers.authorization !== 'Bearer ' + account.token) return json({}, 404);  // (a session of another account: this service knows nothing of it)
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
const dir = await mkdtemp(join(tmpdir(), 'crescent-all-profiles-hub-')), profile = join(dir, 'profile'), editsFile = join(dir, 'qa-edits.jsonl');
// (On Windows a sync switch's value names no file: the browser writes into the folder it marked.)
const traceFile = windows ? join(profile, 'Crescent Sync QA', 'hub-trace.jsonl') : join(dir, 'phone-sync.jsonl');
const SECOND = 'Profile 1';
let cdp, sid, child, folderNow = 'Default', addresses = [];
const args = first => ['--user-data-dir=' + profile, '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--no-default-browser-check', '--use-mock-keychain', '--disable-features=SystemNotifications,MacAppCodeSignClone',
  '--disable-background-networking', ONLY_LOCAL_HOSTS, '--crescent-import-source-root=' + join(dir, 'sources'), '--crescent-config-dir=' + join(dir, 'config'), '--crescent-accounts-origin=' + origin, '--crescent-phone-sync-qa=' + traceFile, '--crescent-host-qa-edits=' + editsFile,
  ...(windows ? ['--disable-component-update', '--media-router=0', '--no-proxy-server', '--crescent-safe-browsing-proxy=off', '--disable-features=SystemNotifications,MediaRouter,DialMediaRouteProvider'] : []),  // (looking for cast devices opens a listener, which the firewall asks about)
  ...(first ? ['--headless=new', '--force-first-run'] : ['--no-first-run', '--headless=new', ...(folderNow ? ['--profile-directory=' + folderNow] : []), ...(windows ? [] : addresses)])];
const until = async (f, what, n = 600) => { for (let i = 0; i < n; i++) { const v = await Promise.resolve().then(f).catch(() => 0); if (v) return v; await pause(100); } throw Error('timed out: ' + what); };
const connect = async () => { const [port, path] = (await until(() => readFile(join(profile, 'DevToolsActivePort'), 'utf8'), 'port')).trim().split('\n'); cdp = await connectCDP('ws://127.0.0.1:' + port + path); };
const targets = async () => (await cdp.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page');
const page = async e => { const r = await cdp.send('Runtime.evaluate', {expression: e, returnByValue: true, awaitPromise: true, userGesture: true}, sid); if (r.exceptionDetails) throw Error('page'); return r.result.value; };
const step = () => page('window.crescentWelcome?.step'); const click = id => page(`document.getElementById('${id}').click()`);
const environment = {...process.env, CRESCENT_CONFIG_DIR: join(dir, 'config')};
const start = async () => {
  await rm(join(profile, 'DevToolsActivePort'), {force: true});
  child = windows ? spawn(binary, args(false), {stdio: 'ignore', env: environment})
    : spawn('/usr/bin/env', ['-i', 'HOME=' + homedir(), 'USER=' + process.env.USER, 'PATH=/usr/bin:/bin', 'TMPDIR=' + tmpdir(), 'LANG=en_US.UTF-8', binary, ...args(false)], {stdio: 'ignore'});
  await connect(); await until(async () => (await targets()).length, 'a window');
  // Windows: a web link on the command line opens in a Quick Window (Settings > Links), whose page is no tab of the Profile. It is opened as a tab of the one window there is.
  if (windows) for (const url of addresses) await cdp.send('Target.createTarget', {url, browserContextId: (await targets())[0].browserContextId});
};
// Windows: every quit that was asked for must end the browser by itself and leave no process of it (a Profile that is loaded with no window must not keep it running).
const notQuit = [];
const ended = async () => {
  if (!windows) return;
  const left = await leftOver(profile);
  if (left.length) { notQuit.push(`${left.length} processes left`); for (const pid of left) try { process.kill(pid, 'SIGKILL'); } catch {} await pause(1000); }
};
const stop = async () => { const c = child; const gone = new Promise(ok => c.once('exit', ok)); cdp.send('Browser.close').catch(() => {}); const timer = setTimeout(() => { notQuit.push('still running 30 s after it was asked to quit'); if (windows) killTree(c, profile); else c.kill('SIGKILL'); }, 30000); await gone; clearTimeout(timer); child = null; try { cdp.close(); } catch {} await ended(); await pause(1500); };  // (one that does not quit in 30 s is killed)
const trace = async () => (await readFile(traceFile, 'utf8').catch(() => '')).split('\n').filter(Boolean).flatMap(l => { try { return [JSON.parse(l)]; } catch { return []; } });
const results = [];
const record = (what, ok, more = '') => { results.push(!!ok); console.log(`${ok ? 'OK  ' : 'FAIL'} ${what}${more ? ' (' + more + ')' : ''}`); };
const waited = async (check, ms, step = 500) => { const t0 = Date.now(); for (;;) { if (await Promise.resolve().then(check).catch(() => false)) return Math.round((Date.now() - t0) / 100) / 10; if (Date.now() - t0 > ms) return null; await pause(step); } };
const json = async f => JSON.parse(await readFile(f, 'utf8').catch(() => '{}'));
const prefsFile = folder => join(profile, folder, 'Preferences');
const recordFile = async () => join(await syncDir(), 'published.json');
// A command of the browser's own, pressed on the page `url`: on Ctrl+Shift and a function key (chromium-crash-fixture.mjs has the same table: the command, the Windows key code, the macOS key code).
const KEYS = {pin: [35013, 'F11', 122, 103]};
const bindKeys = async () => { const f = join(profile, 'Local State'), state = await json(f); state.crescent ??= {}; state.crescent.shortcut_overrides = {version: 2, bindings: Object.fromEntries(Object.values(KEYS).map(([id, , key]) => [String(id), {key, modifiers: 2 | 4, priority: 'browser'}]))}; delete state.crescent.shortcut_overrides_moved; await writeFile(f, JSON.stringify(state)); };
const press = async (command, url) => {
  const target = await until(async () => (await targets()).find(t => t.url === url), 'the page ' + url), {sessionId} = await cdp.send('Target.attachToTarget', {targetId: target.targetId, flatten: true});
  const [, key, windowsVirtualKeyCode, nativeVirtualKeyCode] = KEYS[command];
  // (Windows gives a command key only to the window that is active, which one shown by a program in the background is not)
  if (windows) { await cdp.send('Target.activateTarget', {targetId: target.targetId}).catch(() => {}); await pause(100); }
  for (const type of ['rawKeyDown', 'keyUp']) cdp.send('Input.dispatchKeyEvent', {type, modifiers: 2 | 8, windowsVirtualKeyCode, nativeVirtualKeyCode: windows ? windowsVirtualKeyCode : nativeVirtualKeyCode, key, code: key}, sessionId).catch(() => {});
  await pause(700);
};
const readPrefs = async folder => (await json(prefsFile(folder))).crescent ?? {};
const editPrefs = async (folder, change) => { const p = await json(prefsFile(folder)); p.crescent ??= {}; change(p.crescent); await writeFile(prefsFile(folder), JSON.stringify(p)); };
const syncDir = async () => { for (const d of await readdir(profile, {withFileTypes: true})) if (d.isDirectory() && (await readdir(join(profile, d.name))).includes('published.json')) return join(profile, d.name); return null; };
const told = async () => { const d = await syncDir(); return d ? (await json(join(d, 'published.json'))).nodes ?? [] : []; };
const live = async type => (await told()).filter(n => n.t === type && !n.x);
const has = async (type, raw) => (await live(type)).some(n => n.id.endsWith('_' + raw));
const trashed = async () => (await told()).filter(n => n.x).map(n => n.id);
// The browser is started on one Profile; which Profiles get a window back is what Local State says were last open.
const startOn = async (folder, open, urls = [], every = false) => {
  const f = join(profile, 'Local State'), state = await json(f);
  state.profile ??= {}; state.profile.last_active_profiles = open; state.profile.last_used = folder;
  await writeFile(f, JSON.stringify(state));
  folderNow = every ? '' : folder; addresses = urls;  // (a start that names a Profile opens only that one)
  await start();
};
const home = randomUUID(), other = randomUUID(), docs = randomUUID();
const pins = (space, path) => Array.from({length: 8}, (_, i) => ({id: randomUUID(), url: origin + `/page-${path}-${i}`, title: `${path} ${i}`, space}));
const first = pins(home, 'first'), second = pins(other, 'second');
try {
  await mkdir(join(dir, 'sources'), {recursive: true}); await mkdir(join(dir, 'downloads'));
  if (windows) {
    // The browser marks an empty data folder as a test run's; a Hub in an unmarked one would listen on the network. Nothing below happens without the mark.
    await mkdir(profile);
    folderNow = '';
    child = spawn(binary, args(false), {stdio: 'ignore', env: environment}); await connect();
    await until(async () => existsSync(join(profile, 'Crescent Sync QA', 'mark')), 'the browser marked its data folder', 300);
    await stop(); folderNow = 'Default';
    await rm(traceFile, {force: true});
  }
  await mkdir(join(profile, 'Default'), {recursive: true});
  await writeFile(join(profile, 'Default/Preferences'), JSON.stringify({download: {default_directory: join(dir, 'downloads'), prompt_for_download: false}}));
  await rm(join(profile, 'DevToolsActivePort'), {force: true});  // (of the run that marked the folder)
  child = spawn(binary, args(true), {stdio: 'ignore', env: environment}); await connect();
  const w = await until(async () => (await targets()).find(t => t.url === 'chrome://crescent-welcome/'), 'welcome'); ({sessionId: sid} = await cdp.send('Target.attachToTarget', {targetId: w.targetId, flatten: true}));
  await until(async () => await step() === 1 && await page("!document.getElementById('setup-signin').closest('[hidden]')"), 'email form');
  await page(`(()=>{document.getElementById('setup-email-address').value='${account.email}';document.getElementById('setup-password').value='x-synthetic-password';document.getElementById('setup-email').requestSubmit();})()`);
  await until(async () => await step() === 9, 'hub choices'); await until(() => page("!!document.getElementById('plan-go-free')&&!document.getElementById('plan-go-free').disabled"), 'free');
  await page("document.getElementById('devices-panel').hidden&&document.getElementById('use-devices').click()"); await click('plan-go-free'); await until(async () => await step() === 10, 'kit'); await until(() => page("!document.getElementById('kit-save').disabled"), 'kit ready');
  await click('kit-continue'); await until(() => hub.ready, 'hub ready');
  await pause(2000); cdp.send('Browser.close').catch(() => {}); await new Promise(ok => child.once('exit', ok)); child = null; cdp.close(); await ended();
  await editPrefs('Default', c => { c.onboarding = {...c.onboarding, completed: true}; c.workspace_registry = {version: 1, spaces: [{id: home, name: 'Home'}]}; c.kept_pins = first; });
  await mkdir(join(profile, SECOND), {recursive: true});
  await writeFile(prefsFile(SECOND), JSON.stringify({crescent: {onboarding: {completed: true}, workspace_registry: {version: 1, spaces: [{id: other, name: 'Second'}]}, sidebar_folders: {version: 1, folders: [{id: docs, name: 'Docs', space_id: other, parent_id: ''}]}, kept_pins: second}}));

  // ---- 1. started on the second Profile only: the account's own Profile has no window ----
  await startOn(SECOND, [SECOND]);
  const both = await waited(async () => (await live('pin')).length === 16, 120000);
  record('both Profiles are told to the Hub, the one with no window too', both !== null, `${(await live('pin')).length} of 16 pins`);
  await pause(15000); await stop();

  // ---- 2. changed on the disk of the second Profile while nothing ran; only the first gets a window ----
  const added = randomUUID(), removed = second[7].id;
  await editPrefs(SECOND, c => { c.kept_pins = [...c.kept_pins.filter(p => p.id !== removed), {id: added, url: origin + '/added-on-disk', title: 'Added', space: other}]; c.workspace_registry.spaces[0].name = 'Second renamed'; });
  const before = JSON.stringify(await readPrefs(SECOND)), trashBefore = (await trashed()).length;
  await startOn('Default', ['Default']);
  const newTold = await waited(async () => await has('pin', added) && (await live('space')).some(n => String(n.m).includes('Second renamed')), 90000);
  record('a pin and a rename found on the disk of a Profile with no window are told', newTold !== null, newTold === null ? '' : newTold + ' s');
  await pause(45000);
  record('a pin its list lacks, with no record of a deletion, is not removed from the Hub', await has('pin', removed) && (await trashed()).length === trashBefore, `${(await trashed()).length - trashBefore} more in the Trash`);
  await stop();
  record('the Profile with no window was not rewritten', JSON.stringify(await readPrefs(SECOND)) === before);

  // ---- 3. a deletion, and the last window of its Profile closed a second later ----
  const took = [];
  for (let round = 0; round < 3; round++) {
    const url = origin + '/in-second-profile';
    await startOn(SECOND, ['Default', SECOND], [url]);
    const inSecond = await until(async () => (await targets()).find(t => t.url === url), 'a window of the second Profile');
    await pause(20000);
    const doomed = second[round].id, mark = (await trace()).length;
    await writeFile(editsFile, JSON.stringify({op: 'remove', type: 'pin', raw: doomed}) + '\n');
    const made = await until(async () => (await trace()).slice(mark).find(e => e.event === 'qa-edits'), 'the browser made the deletion', 300);
    await pause(1000);
    const t0 = Date.now();
    const open = async () => (await targets()).filter(t => t.browserContextId === inSecond.browserContextId);
    // (closing the last page leaves a blank one; closing that one closes the window)
    const closed = await waited(async () => { for (const t of await open()) await cdp.send('Target.closeTarget', {targetId: t.targetId}).catch(() => {}); await pause(300); return (await open()).length === 0; }, 10000, 100);
    const there = await waited(async () => !await has('pin', doomed), 120000, 250);
    console.log(`     round ${round}: made ${made.made}, pages left ${(await open()).map(t => t.url).join(' ') || 'none'}, on the Hub ${there === null ? 'not' : 'yes'}`);
    took.push(made.made === 1 && closed !== null && there !== null ? (Date.now() - t0) / 1000 : null);
    await stop();
  }
  record('a deletion made just before its Profile\'s last window closed is on the Hub within 15 s, 3 times', took.every(t => t !== null && t < 15), took.join(' '));
  record('nothing else went to the Trash', (await trashed()).length === trashBefore + 3, `${(await trashed()).length - trashBefore} more, 3 deleted`);

  // ---- 4. a page in a folder that is in the Hub's Trash, found on the disk of a Profile with no window ----
  await startOn(SECOND, ['Default', SECOND], [origin + '/again']);
  await pause(15000);
  await writeFile(editsFile, JSON.stringify({op: 'remove', type: 'folder', raw: docs}) + '\n');
  await until(async () => !await has('folder', docs), 'the folder is deleted', 900);
  await stop();
  const late = randomUUID(), beside = randomUUID();
  await editPrefs(SECOND, c => {
    c.sidebar_folders = {version: 1, folders: [...(c.sidebar_folders?.folders ?? []), {id: docs, name: 'Docs', space_id: other, parent_id: ''}]};
    c.kept_pins = [...c.kept_pins, {id: late, url: origin + '/late', title: 'Late', space: other, folder: docs}, {id: beside, url: origin + '/beside', title: 'Beside', space: other}];
  });
  await startOn('Default', ['Default']);
  const lateTold = await waited(async () => await has('pin', late) && await has('pin', beside), 90000);
  const place = (await live('pin')).find(n => n.id.endsWith('_' + late))?.p ?? '';
  record('a page in a folder that is in the Trash is told at a live place, with no window', lateTold !== null && place.endsWith('_' + other), `${lateTold === null ? 'not told' : lateTold + ' s'}, under ${place.slice(-12)}`);

  // ---- 5. what Settings says while a change holds still, and once it is sent ----
  const linesOf = async folder => (await trace()).filter(e => e.event === 'profiles').map(e => e.lines.find(l => l.folder === folder)).filter(Boolean);
  await until(async () => (await linesOf('Default')).at(-1)?.summary === 'Synced', 'the first Profile is synced', 900);
  const seen = (await linesOf('Default')).length;
  await writeFile(editsFile, JSON.stringify({op: 'remove', type: 'pin', raw: first[6].id}) + '\n');
  await until(async () => !await has('pin', first[6].id), 'the deletion is on the Hub', 900);
  await until(async () => (await linesOf('Default')).at(-1)?.summary === 'Synced', 'synced again', 900);
  const said = (await linesOf('Default')).slice(seen).map(l => l.summary);
  record('Settings does not say Synced while a change waits to be sent', said[0] === 'Syncing' && said.at(-1) === 'Synced', said.join(', '));
  await stop();

  // ---- 6. the files of the second Profile, or the Hub's record of it, are yesterday's, or everything of sync's own is lost ----
  {
    await bindKeys();
    const names = async () => (await live('space')).map(n => JSON.parse(n.m ?? '{}').name).sort().join(), here = async () => (await readPrefs(SECOND)).workspace_registry.spaces.map(one => one.name).join(), page = origin + '/pinned-today';
    const everything = async () => (await told()).filter(n => !n.x && n.t !== 'profile').map(n => [n.id, n.t, n.p, n.t === 'pin' ? JSON.parse(n.c ?? '{}').url : n.m].join(' ')).sort();
    const files = async () => ({prefs: await readFile(prefsFile(SECOND), 'utf8'), record: await readFile(await recordFile(), 'utf8')});
    await startOn(SECOND, [SECOND]); await pause(20000); await stop();
    const yesterday = await files();
    await editPrefs(SECOND, c => { c.workspace_registry.spaces[0].name = 'Second of today'; });
    await startOn(SECOND, [SECOND], [page]);
    await until(async () => (await targets()).some(t => t.url === page), 'the page');
    await pause(4000);
    await press('pin', page);
    const day = await waited(async () => (await names()).includes('Second of today') && (await live('pin')).some(n => String(n.c).includes('/pinned-today')), 90000);
    await pause(15000); await stop();
    const today = await files(), was = await everything();
    record('a day passed: a Space renamed and a page pinned with the key', day !== null && (await readPrefs(SECOND)).kept_pins.some(one => one.url === page), day === null ? await names() : day + ' s');
    for (const [what, back] of [['the Preferences of yesterday', () => writeFile(prefsFile(SECOND), yesterday.prefs)], ['the record of yesterday', async () => writeFile(await recordFile(), yesterday.record)],
      ['ids, record and list of Profiles lost', async () => { for (const name of await readdir(await syncDir())) if (/^(ids|published|profiles)[^/]*\.json/.test(name)) await rm(join(await syncDir(), name)); }]]) {
      await writeFile(prefsFile(SECOND), today.prefs); await writeFile(await recordFile(), today.record);
      const folder = await syncDir();
      await back();
      await startOn('Default', ['Default']); await pause(45000); await stop();
      const closed = existsSync(join(folder, 'published.json')) ? await names() : '';
      await startOn(SECOND, [SECOND]);
      const settled = await waited(async () => (await everything()).join('\n') === was.join('\n'), 90000);
      await pause(15000); await stop();
      const now = await everything();
      record(`${what}: nothing of the day is undone or made twice, and the Profile is as the day left it`, settled !== null && now.join('\n') === was.join('\n') && (await here()).includes('Second of today') && (await readPrefs(SECOND)).kept_pins.filter(one => one.url === page).length === 1,
        `${now.length} of ${was.length} things; ${closed} ; ${await here()} ${now.filter(one => !was.includes(one)).slice(0, 3).join(' | ')}`);
    }
  }

  // ---- 7. who may sign out on the Hub's computer: a saved session of a Profile that was not opened in this run does not count ----
  {
    const name = sessionName(join(profile, 'Default')), own = join(profile, 'Default', 'Crescent Cloud', name), copy = join(profile, SECOND, 'Crescent Cloud', name);
    await mkdir(join(profile, SECOND, 'Crescent Cloud'), {recursive: true}); await cp(own, copy);
    const f = join(profile, 'Local State'), state = await json(f);
    state.crescent.profile_accounts = {...state.crescent.profile_accounts, [SECOND]: account.id};
    await writeFile(f, JSON.stringify(state));
    const may = async () => (await trace()).filter(e => e.event === 'profiles').at(-1)?.maySignOut;
    await startOn('Default', ['Default']); await pause(25000);
    const closed = await may(); await stop();
    await startOn(SECOND, ['Default', SECOND], [], true);  // (both are loaded, and the account service is asked about both sessions)
    const open = await waited(async () => await may() === true, 40000); await stop();
    record('beside a saved session that nobody has checked in this run the Hub\'s computer stays signed in; beside a confirmed one a Profile may sign out', closed === false && open !== null, `${closed}, ${open}`);
    await rm(join(profile, SECOND, 'Crescent Cloud'), {recursive: true});
    const after = await json(f); delete after.crescent.profile_accounts[SECOND]; await writeFile(f, JSON.stringify(after));
  }

  // ---- 8. the second Profile is signed in to another account, something is added in it, and that account signs out ----
  const stranger = {email: 'other-host-qa@example.invalid', password: 'synthetic-other-password', token: 'sessionTokenOtherHostQa1234567', id: 'acct-other-host-qa', name: 'Other host QA'};
  const theirs = windows ? {origin, account: stranger, close: async () => { signingIn = null; }} : await startFakeAccounts({account: stranger});
  if (windows) signingIn = stranger;
  const otherData = await mkdtemp(join(dir, 'other-'));
  // Windows seals a saved session with a key of its data folder (kept in Local State, sealed for this Windows account): the other browser is given this folder's key, so that the session opens here.
  if (windows) await writeFile(join(otherData, 'Local State'), JSON.stringify({os_crypt: (await json(join(profile, 'Local State'))).os_crypt}));
  const saved = await savedSession(binary, otherData, theirs, windows ? [ONLY_LOCAL_HOSTS] : []), session = join(profile, SECOND, 'Crescent Cloud', basename(saved));
  await theirs.close();
  await mkdir(join(profile, SECOND, 'Crescent Cloud'), {recursive: true}); await cp(saved, session);
  const rows = async () => ((await json(await recordFile())).tb ?? []).filter(row => String(row.c).includes('/open-in-second')).length;
  await rename(session, session + '-later');
  await startOn(SECOND, ['Default', SECOND], [origin + '/open-in-second']);
  const listed = await waited(async () => await rows() === 1, 60000); await stop();
  await rename(session + '-later', session);
  await startOn(SECOND, ['Default', SECOND]);
  const taken = await waited(async () => await rows() === 0, 60000);
  record('the open tabs of a Profile that is signed in to another account are taken off the Hub, or the other devices would list them for good', listed !== null && taken !== null, `listed ${listed}, taken off ${taken}`);
  await pause(5000); await stop();
  const theirPin = randomUUID(), mine = randomUUID();
  await editPrefs(SECOND, c => { c.kept_pins = [...c.kept_pins, {id: theirPin, url: origin + '/theirs', title: 'Theirs', space: other}]; });
  await rm(session, {force: true});
  await editPrefs('Default', c => { c.kept_pins = [...c.kept_pins, {id: mine, url: origin + '/mine', title: 'Mine', space: home}]; });
  const recordBefore = JSON.stringify((await told()).filter(n => n.id.startsWith((n.pr ?? '') + '_' ) || n.t === 'profile').map(n => [n.id, n.p, n.x ?? 0]).sort());
  await startOn('Default', ['Default']);
  const mineTold = await waited(() => has('pin', mine), 90000);
  await pause(20000);
  record('the Hub goes on for its own account\'s Profiles', mineTold !== null);
  record('what was added under another account is not told to this Hub after it signed out', !await has('pin', theirPin));
  const now = (await linesOf(SECOND)).at(-1);
  record('Settings shows that Profile as only on this computer, with Add', now?.summary === 'Only on this computer' && now?.add === true, JSON.stringify(now ?? null));
  const notices = (await trace()).filter(e => e.event === 'profiles').at(-1)?.notices;
  record('and the person is told there that it stopped syncing', notices === 1, String(notices));
  const recordNow = JSON.stringify((await told()).filter(n => n.id.startsWith((n.pr ?? '') + '_' ) || n.t === 'profile').filter(n => !n.id.endsWith(mine)).map(n => [n.id, n.p, n.x ?? 0]).sort());
  record('and nothing of it was removed or moved on the Hub', recordNow === recordBefore);
  await stop();
} catch (error) {
  record('the run went to its end', false, String(error.message ?? error).slice(0, 800));
} finally {
  try { await cdp?.send('Browser.close'); } catch {}
  if (windows) { await pause(3000); if (child) await killTree(child, profile); }
  else child?.kill();
  if (windows) record('every quit that was asked for ended the browser by itself and left no process of it', notQuit.length === 0, notQuit.join('; '));
  await pause(2000);
  server.close(); server.closeAllConnections();
  console.log(`\n${results.filter(Boolean).length} of ${results.length} checks passed; data in ${dir}`);
  process.exit(results.every(Boolean) ? 0 : 1);
}
