// Copyright 2026 Crescent Authors. MIT License.
// macOS only. docs/plans/removals-without-questions.md, 7.5: only a deletion the person asked for removes a Profile from the Hub. The real browser as the computer that HOSTS the Hub (the role that trashes),
// signed in to a stand-in accounts service, with several Profiles, on throwaway data:
//   node tools/chromium-host-profile-deletion-qa.mjs <browser binary> [--label x]
// It checks (each line "<label> | <what> | OK" or FAIL):
//   a. a Profile deleted the way Crescent's dialog deletes it ("dialog"), and the way Chromium's settings page and Profile picker delete one ("settings", "manager") is on the list of deleted Profiles (the purge
//      list) and is trashed on the Hub (the record holds it as gone);
//   b. a Profile that went without the person (a policy that forbids the account, a Profile made and abandoned, a folder and its Local State entry removed while the browser is closed, only its Local State
//      entry removed, an id that changed) is on no list, is not trashed and not purged: the record lets go of it and the Hub keeps it;
//   c. the browser killed right after the person's press, started again: a deletion that happened still counts as theirs (the intent, with the Profile's id and folder, is on disk as soon as Chromium has scheduled
//      the deletion), and one that did not leaves nothing; each press is made by the browser itself and each kill is the press's own (nothing is written into the intent file by this tool);
//   d. a deletion the person asked for is scrubbed as before;
//   e. a folder the host holds (a pending pair: it holds a Hub Profile's id and is not linked) deleted through Crescent's dialog puts nothing on the list and trashes nothing: the Hub Profile of that id is not its to delete.
// A deletion nobody asked for is checked against the Hub too: the Profile is really gone from the browser (its folder, its entry in Local State) and still live in the shared library (the Hub's own counts, from its trace).
// A check that does not hold ends the tool with an error (exit status 1).
// The deletions are pressed by --crescent-profile-deletion-qa=<file> (phone_sync.cc: the same functions the buttons call; never in an official build, and only with --use-mock-keychain).
import {spawn, execFileSync} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {createServer} from 'node:http';
import {mkdtemp, mkdir, readFile, writeFile, rm, readdir, access} from 'node:fs/promises';
import {tmpdir, homedir} from 'node:os';
import {join, resolve, dirname} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {fileURLToPath} from 'node:url';
const here = dirname(fileURLToPath(import.meta.url));
const {connectCDP} = await import(join(here, 'chromium-cdp-client.mjs')); const {ONLY_LOCAL_HOSTS} = await import(join(here, 'chromium-test-process.mjs'));
const flag = name => { const i = process.argv.indexOf(name); return i === -1 ? undefined : process.argv[i + 1]; };
const app = process.argv[2], label = flag('--label') ?? 'host';
if (process.platform !== 'darwin' || !app) throw Error('Run on macOS with the browser app (CrescentQA.app).');
const binary = join(app, 'Contents/MacOS/Crescent Browser'), account = {email: 'del@example.invalid', token: 'sessionTokenDeletion12345678', id: 'acct-deletion', name: 'Deletion'};
const R = randomUUID(), hub = {role: 'none', initialized: false, ready: false, relationship: R, hosting: 'personal'};
let log = [], origin;
const report = (what, ok) => { console.log(`${label} | ${what} | ${ok ? 'OK' : 'FAIL'}`); if (!ok) process.exitCode = 1; };
const server = createServer(async (q, s) => { const json = (b, c = 200) => { s.writeHead(c, {'Content-Type': 'application/json', 'Cache-Control': 'no-store'}); s.end(JSON.stringify(b)); };
  const path = new URL(q.url, origin).pathname; const ch = []; for await (const c of q) ch.push(c); const b = ch.length ? JSON.parse(Buffer.concat(ch)) : {};
  log.push({at: Date.now(), path, action: b.action});
  if (path === '/api/config') return json({providers: [], nativeOAuthLoopback: false});
  if (path === '/api/auth/sign-in/email') return json({token: account.token, user: {id: account.id, email: account.email, emailVerified: true, name: account.name}});
  if (path === '/api/auth/get-session') return json({session: {id: 'qa'}, user: {id: account.id, name: account.name, email: account.email, emailVerified: true}});
  if (path === '/api/hub-setup') { if (b.action === 'claim' && hub.role === 'none') hub.role = 'host'; else if (b.action === 'ready' && hub.role === 'host') hub.ready = true; else if (b.action === 'initialized') hub.initialized = hub.ready = true;
    return json(hub.role === 'none' ? {role: 'none', initialized: false, ready: false} : {...hub, canRelease: false}); }
  if (path === '/api/link' && q.method === 'POST') return json({id: 'link-0123456789abcdef'}, 201);
  if (path === '/api/link') return json({requests: []});
  return json({}, 404); });
await new Promise(ok => server.listen(0, '127.0.0.1', ok)); origin = 'http://127.0.0.1:' + server.address().port;
const dir = await mkdtemp(join(tmpdir(), 'crescent-profdel-')), profile = join(dir, 'profile'), hubDir = join(profile, 'Crescent Sync'), qaFile = join(dir, 'press.jsonl'), trace = join(dir, 'trace.jsonl');
let cdp, sid, child;
const args = first => ['--user-data-dir=' + profile, '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--no-default-browser-check', '--use-mock-keychain', '--disable-features=SystemNotifications,MacAppCodeSignClone',
  '--disable-background-networking', ONLY_LOCAL_HOSTS, '--crescent-import-source-root=' + join(dir, 'sources'), '--crescent-accounts-origin=' + origin, '--crescent-profile-deletion-qa=' + qaFile, '--crescent-phone-sync-qa=' + trace,
  ...(first ? ['--headless=new', '--force-first-run'] : ['--no-first-run', '--headless=new'])];
const until = async (f, what, n = 600) => { for (let i = 0; i < n; i++) { const v = await Promise.resolve().then(f).catch(() => 0); if (v) return v; await pause(100); } throw Error('timed out: ' + what); };
const connect = async () => { const [port, path] = (await until(() => readFile(join(profile, 'DevToolsActivePort'), 'utf8'), 'port')).trim().split('\n'); cdp = await connectCDP('ws://127.0.0.1:' + port + path); };
const targets = async () => (await cdp.send('Target.getTargets')).targetInfos.filter(t => t.type === 'page');
const page = async e => { const r = await cdp.send('Runtime.evaluate', {expression: e, returnByValue: true, awaitPromise: true, userGesture: true}, sid); if (r.exceptionDetails) throw Error('page'); return r.result.value; };
const step = () => page('window.crescentWelcome?.step'); const click = id => page(`document.getElementById('${id}').click()`);
const start = async () => { await rm(join(profile, 'DevToolsActivePort'), {force: true}); child = spawn('/usr/bin/env', ['-i', 'HOME=' + homedir(), 'USER=' + process.env.USER, 'PATH=/usr/bin:/bin', 'TMPDIR=' + tmpdir(), 'LANG=en_US.UTF-8', binary, ...args(false)], {stdio: 'ignore'}); await connect(); await until(async () => (await targets()).length, 'a window'); };
const stop = async () => { const gone = new Promise(ok => child.once('exit', ok)); cdp.send('Browser.close').catch(() => {}); const timer = setTimeout(() => { try { process.kill(child.pid, 'SIGKILL'); } catch {} }, 60000); await gone; clearTimeout(timer); child = null; try { cdp.close(); } catch {} await pause(1500); };
const kill = async () => { const gone = new Promise(ok => child.once('exit', ok)); process.kill(child.pid, 'SIGKILL'); await gone; child = null; try { cdp.close(); } catch {} await pause(500); };
const localStateFile = join(profile, 'Local State');
const editLocalState = async f => { const state = JSON.parse(await readFile(localStateFile, 'utf8')); f(state); await writeFile(localStateFile, JSON.stringify(state)); };
const press = (folder, how) => writeFile(qaFile, JSON.stringify({folder, how}) + '\n', {flag: 'a'});
const exists = async path => access(path).then(() => true, () => false);
const read = async (f, fallback) => { try { return JSON.parse(await readFile(f, 'utf8')); } catch { return fallback; } };
const deletedList = async () => (await read(join(hubDir, 'deleted-profiles.json'), {profiles: []})).profiles ?? [];
const record = async () => (await read(join(hubDir, 'published.json'), {nodes: []})).nodes ?? [];
// What the record says of a Profile: 'live' (listed), 'gone' (listed as trashed: the Hub moves it and what it held to the Trash), 'none' (not in it).
const recordOf = async id => { const nodes = (await record()).filter(n => n.id === id || (n.id ?? '').startsWith(id + '_')); if (!nodes.length) return 'none'; return nodes.every(n => n.x) ? 'gone' : 'live'; };
const inList = async id => (await deletedList()).some(p => p.id === id);
const prefsOf = folder => join(profile, folder, 'Preferences');
const folders = {};  // name -> {folder, id}
// A Profile that is not loaded: its Preferences (its id, one Space) and its entry in Local State are enough for the host to list it from disk.
async function addProfile(name, folder) {
  const id = randomUUID(); folders[name] = {folder, id};
  await mkdir(join(profile, folder), {recursive: true});
  await writeFile(prefsOf(folder), JSON.stringify({crescent: {profile_id: id, onboarding: {completed: true}, workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: 'Space of ' + name}]}}}));
  await writeFile(join(profile, folder, 'crescent-profile-id.txt'), id + '\n');
  await editLocalState(state => { state.profile ??= {}; state.profile.info_cache ??= {}; state.profile.info_cache[folder] = {name, is_ephemeral: false, is_omitted_in_profile_list: false}; });
  return id;
}
// A Profile taken out of Local State by hand is taken out of the browser's list of the Profiles it opens at the start as well (else Chromium makes a new, empty one in its folder).
const forgetInLocalState = (state, folder) => { delete state.profile.info_cache[folder]; state.profile.last_active_profiles = (state.profile.last_active_profiles ?? []).filter(f => f !== folder); if (state.profile.last_used === folder) state.profile.last_used = 'Default'; };
const listedInLocalState = async folder => !!(await read(localStateFile, {})).profile?.info_cache?.[folder];
// The Hub's own counts, from the trace of its looks ("hub-look": live Spaces, nodes in the Trash): the library the other computers share.
const looks = async () => (await readFile(trace, 'utf8').catch(() => '')).split('\n').filter(Boolean).flatMap(l => { try { const e = JSON.parse(l); return e.event === 'hub-look' ? [e] : []; } catch { return []; } });
// The counts of a look made after this moment (one look is skipped: it may have begun before), so that what an earlier deletion trashed is counted already.
const hubNow = async () => { const all = await looks(); if (!all.length) return null; const n = all.length; const last = await until(async () => { const now = await looks(); return now.length > n + 1 && now.at(-1); }, 'a look of the Hub', 3000).catch(() => null); return last ? {spaces: last.hubSpaces, trashed: last.hubTrashed} : null; };
const sees = id => until(async () => (await recordOf(id)) === 'live', 'the record lists ' + id, 1800).then(() => true, () => false);
try {
  await mkdir(join(dir, 'sources'), {recursive: true}); await mkdir(join(dir, 'downloads')); await mkdir(join(profile, 'Default'), {recursive: true});
  await writeFile(join(profile, 'Default/Preferences'), JSON.stringify({download: {default_directory: join(dir, 'downloads'), prompt_for_download: false}}));
  child = spawn(binary, args(true), {stdio: 'ignore'}); await connect();
  const w = await until(async () => (await targets()).find(t => t.url === 'chrome://crescent-welcome/'), 'welcome'); ({sessionId: sid} = await cdp.send('Target.attachToTarget', {targetId: w.targetId, flatten: true}));
  await until(async () => await step() === 1 && await page("!document.getElementById('setup-signin').closest('[hidden]')"), 'email form');
  await page(`(()=>{document.getElementById('setup-email-address').value='${account.email}';document.getElementById('setup-password').value='x-synthetic-password';document.getElementById('setup-email').requestSubmit();})()`);
  await until(async () => await step() === 9, 'hub choices'); await until(() => page("!!document.getElementById('plan-go-free')&&!document.getElementById('plan-go-free').disabled"), 'free');
  await page("document.getElementById('devices-panel').hidden&&document.getElementById('use-devices').click()"); await click('plan-go-free'); await until(async () => await step() === 10, 'kit'); await until(() => page("!document.getElementById('kit-save').disabled"), 'kit ready');
  await click('kit-continue'); await until(() => hub.ready, 'hub ready'); await pause(2000); cdp.send('Browser.close').catch(() => {}); await new Promise(ok => child.once('exit', ok)); child = null; cdp.close(); await pause(1500);
  { const first = JSON.parse(await readFile(join(profile, 'Default/Preferences'), 'utf8')).crescent?.profile_id, file = (await readFile(join(profile, 'Default/crescent-profile-id.txt'), 'utf8').catch(() => '')).trim();
    report('a brand-new Profile that signed in and set up the Hub at once has its id, and its file says it', /^[0-9a-f-]{36}$/.test(first ?? '') && first === file); }
  const pf = join(profile, 'Default/Preferences'); const defaults = JSON.parse(await readFile(pf, 'utf8')); defaults.crescent ??= {}; defaults.crescent.onboarding = {...defaults.crescent.onboarding, completed: true}; await writeFile(pf, JSON.stringify(defaults));

  // Profiles for the deletions the person asks for, and for the ones nobody asked for, and a control that nothing touches.
  const names = {control: 'Profile 1', dialog: 'Profile 2', settings: 'Profile 3', manager: 'Profile 4', policy: 'Profile 5', creating: 'Profile 6', lostfolder: 'Profile 7', lostentry: 'Profile 8', changedid: 'Profile 9', killed: 'Profile 10', killedgone: 'Profile 11', held: 'Profile 12'};
  for (const [name, folder] of Object.entries(names)) await addProfile(name, folder);
  await start();
  const listed = await Promise.all(Object.keys(names).map(async name => [name, await sees(folders[name].id)]));
  report('the host listed every Profile in its record', listed.every(([, ok]) => ok));
  if (!listed.every(([, ok]) => ok)) console.log(label, 'not listed:', listed.filter(([, ok]) => !ok).map(([n]) => n).join(','), JSON.stringify((await record()).slice(0, 6)));
  const idOf = name => folders[name].id;

  const onlyC = process.argv.includes('--only-c');  // (just the crashes of c: the rest is skipped)
  if (onlyC) await stop();
  else {
  // a. the person's deletions
  for (const how of ['dialog', 'settings', 'manager']) {
    await press(names[how], how);
    const gone = await until(async () => !(await exists(join(profile, names[how]))) || !(await listedInLocalState(names[how])) || (await inList(idOf(how))), `${how} deletion`, 300).then(() => true, () => false);
    await until(async () => (await inList(idOf(how))) && (await recordOf(idOf(how))) === 'gone', `${how}: on the list and trashed in the record`, 1200).catch(() => {});
    report(`a. deleted with "${how}": on the list of deleted Profiles`, gone && await inList(idOf(how)));
    report(`a. deleted with "${how}": trashed (the record holds it as gone: ${await recordOf(idOf(how))})`, (await recordOf(idOf(how))) === 'gone');
  }
  // b. nobody asked
  for (const how of ['policy', 'creating']) {
    const before = await hubNow();
    await press(names[how], how);
    // Really deleted: its folder or its entry in Local State is gone from the browser (a check that waits for nothing would pass when the press did nothing).
    const removed = await until(async () => !(await exists(join(profile, names[how]))) || !(await listedInLocalState(names[how])), `${how}: the browser deleted the Profile`, 300).then(() => true, () => false);
    await until(async () => (await recordOf(idOf(how))) === 'none', `${how}: the record let go of it`, 300).catch(() => {});
    await pause(4000);
    const after = await hubNow();
    report(`b. deleted by "${how}": the Profile is really gone from the browser`, removed);
    report(`b. deleted by "${how}": on no list, not trashed (the record lets go of it: ${await recordOf(idOf(how))}, listed: ${await inList(idOf(how))})`, !(await inList(idOf(how))) && (await recordOf(idOf(how))) !== 'gone');
    report(`b. deleted by "${how}": still live in the shared library (the Hub's Spaces ${before?.spaces} -> ${after?.spaces}, in its Trash ${before?.trashed} -> ${after?.trashed})`, !!before && !!after && after.spaces === before.spaces && after.trashed === before.trashed);
  }
  report('the control Profile is untouched (live, on no list)', (await recordOf(idOf('control'))) === 'live' && !(await inList(idOf('control'))));
  await stop();

  // b. gone while the browser is closed: folder and entry; only the entry; the id changed.
  await rm(join(profile, names.lostfolder), {recursive: true, force: true});
  await editLocalState(state => { forgetInLocalState(state, names.lostfolder); forgetInLocalState(state, names.lostentry); });
  const changed = JSON.parse(await readFile(prefsOf(names.changedid), 'utf8')); changed.crescent.profile_id = randomUUID(); await writeFile(prefsOf(names.changedid), JSON.stringify(changed)); await rm(join(profile, names.changedid, 'crescent-profile-id.txt'), {force: true});
  // The held folder: a pending pair of this Hub (pending-links.json: the folder holds the Hub Profile's id and is not linked), written while the browser is closed; it is read at the start.
  await writeFile(join(hubDir, 'pending-links.json'), JSON.stringify({links: [{folder: names.held, remote: idOf('held')}]}));
  await start(); await pause(30000);
  for (const [what, name] of [['a folder and its Local State entry removed', 'lostfolder'], ['only its Local State entry removed', 'lostentry'], ['the id changed', 'changedid']]) {
    report(`b. ${what}: on no list, not trashed (record: ${await recordOf(idOf(name))}, listed: ${await inList(idOf(name))})`, !(await inList(idOf(name))) && (await recordOf(idOf(name))) !== 'gone');
  }
  report('the control Profile is still untouched', (await recordOf(idOf('control'))) === 'live' && !(await inList(idOf('control'))));

  // e. a held folder (a pending pair: it holds a Hub Profile's id, is not linked): deleted through Crescent's dialog it puts nothing on the list and trashes nothing.
  { const held = idOf('held'), before = await hubNow();
    await press(names.held, 'dialog');
    const removed = await until(async () => !(await exists(join(profile, names.held))) || !(await listedInLocalState(names.held)), 'the held folder was deleted', 300).then(() => true, () => false);
    await pause(8000);
    const after = await hubNow();
    report('e. the held folder was really deleted by the dialog', removed);
    report(`e. its Hub Profile is on no list of deleted Profiles and is not trashed (record: ${await recordOf(held)}, listed: ${await inList(held)})`, !(await inList(held)) && (await recordOf(held)) !== 'gone');
    report(`e. and is still live in the shared library (the Hub's Spaces ${before?.spaces} -> ${after?.spaces}, in its Trash ${before?.trashed} -> ${after?.trashed})`, !!before && !!after && after.spaces === before.spaces && after.trashed === before.trashed); }
  await stop();
  }

  // c. killed right after the person's press, twice: the press itself kills the browser (settings-and-die), so the intent on disk is what the browser wrote and nothing is put there by this tool.
  const askedFile = join(hubDir, 'asked-deletions.json');
  const askedNow = async () => ((await read(askedFile, {deletions: []})).deletions ?? []);
  const killedByPress = async folder => {
    await start(); await pause(6000);
    const died = new Promise(ok => child.once('exit', ok));
    await press(folder, 'settings-and-die');
    await Promise.race([died, pause(30000)]); child = null; try { cdp.close(); } catch {}
    await rm(qaFile, {force: true});
  };
  // c1. the deletion happened (Chromium's own cleanup removes the folder and its entry at the next start; done here by hand, as the browser that would have done it is dead).
  await killedByPress(names.killedgone);
  { const intent = await askedNow();
    report('c. the browser was killed by the press, and the intent is on disk with the Profile\'s id and its folder (' + JSON.stringify(intent.map(e => e.folder)) + ')', intent.some(e => e.folder === names.killedgone && e.id === idOf('killedgone'))); }
  await rm(join(profile, names.killedgone), {recursive: true, force: true}); await editLocalState(state => { forgetInLocalState(state, names.killedgone); });
  await start(); await pause(15000);
  await until(async () => (await recordOf(idOf('killedgone'))) === 'gone', 'the record forgot it', 1200).catch(() => {});
  report(`c. killed after the press, the folder gone: still the person's (listed: ${await inList(idOf('killedgone'))}, record: ${await recordOf(idOf('killedgone'))})`, (await inList(idOf('killedgone'))) && (await recordOf(idOf('killedgone'))) === 'gone');
  report('c. and its intent is gone from the file once the list holds it', !(await askedNow()).some(e => e.folder === names.killedgone));
  await stop();
  // c2. the deletion did not happen (the kill came before Chromium recorded it) or did (it is then the same as c1): either way nothing is left to trip over.
  await killedByPress(names.killed);
  { const intent = await askedNow();
    report('c. a second press: the intent is on disk with the Profile\'s id and its folder', intent.some(e => e.folder === names.killed && e.id === idOf('killed'))); }
  const survived = await exists(join(profile, names.killed)) && await listedInLocalState(names.killed);
  console.log(label, '| c. the deletion had', survived ? 'not' : '', 'reached Chromium\'s own record when the kill came');
  await start(); await pause(30000);
  report(`c. killed after the press, the deletion did not happen: nothing trashed (exists: ${await exists(join(profile, names.killed))}, listed: ${await inList(idOf('killed'))})`, survived ? !(await inList(idOf('killed'))) && (await recordOf(idOf('killed'))) !== 'gone' : await inList(idOf('killed')));
  report('c. the intent file is cleared', !(await exists(askedFile)));
  report('the control Profile is still untouched at the end', (await recordOf(idOf('control'))) === 'live' && !(await inList(idOf('control'))));
  await stop();
  console.log(label, 'list at the end:', JSON.stringify((await deletedList()).map(p => p.folder)));
} catch (e) { console.log(label, 'ERROR', e.message, JSON.stringify(log.slice(-5))); process.exitCode = 1; }
finally { try { await cdp?.send('Browser.close'); } catch {} child?.kill(); await pause(3000); try { execFileSync('/usr/bin/pkill', ['-f', 'user-data-dir=' + profile]); } catch {} if (process.env.CRESCENT_QA_KEEP) console.error('kept ' + dir); else await rm(dir, {recursive: true, force: true}).catch(() => {}); server.close(); server.closeAllConnections(); process.exit(); }
