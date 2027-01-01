// Copyright 2026 Crescent Authors. MIT License.
// Windows only. A library moved from a PC's own Hub to Crescent Cloud and home again, end to end, with everything on this computer: the accounts Worker (crescent-cloud/apps/accounts, only read) and
// the sync Worker run under local workerd behind two servers on 127.0.0.1 (windows-cloud-qa-services.mjs), with an account made up for the run. Real browsers: the first PC becomes the account's Hub
// through Welcome, a second one joins it with a pairing code. The move is asked for by the file of --crescent-hosted-move-qa (chromium/crescent/hosted_move_policy.h: ParseQa), and what Crescent Cloud
// holds is read by a computer of the native driver (crescent_hosted_replica) that the first PC lets in. A build that is not official only. No host name resolves and nothing listens anywhere but
// 127.0.0.1. One stand-in: a PC signs in with an email and a password here, which makes no computer session (a real one signs in through the system's browser), so the run's database records every
// session of the made-up account as a computer's. Two more stand-ins in the local sync service (windows-cloud-qa-services.mjs): its wait after a
// move home is cut to seconds, and the larger plan has seats for every computer the run reads with.
// What it checks:
//   setup     the first PC is the Hub with two Profiles, Spaces, folders, pins and Favorites; the second PC joins; the accounts service is told the first is a Windows computer;
//   cancel    an upload, and a move home, cancelled leave things as they were;
//   upload    the whole library arrives on Crescent Cloud, the old Hub folder is set aside, no Hub runs, and edits go on syncing;
//   follow    the second PC follows the library to Crescent Cloud;
//   home      the library, with what was changed on the Cloud, is in a Hub on the first PC again, a third PC that joins that Hub gets all of it, and the pairing with the Cloud is gone;
//   kill      the browser ended by force with a request of the move held at each of its states, both ways, and started again: the move ends by itself;
//   held      a file of a folder the move renames is held open by another program: the move waits, nothing is half moved, and it goes on when the file is let go;
//   services  the services gone during a move, and back, with an edit made meanwhile.
// Throughout: the library is compared by id and content, and a Hub never answers on a computer that has its pairing with Crescent Cloud in place (sampled while a move runs).
//
// Usage: node tools/windows-library-move-qa.mjs <chrome.exe> <scratch folder> <crescent_hosted_replica.exe> <crescent-cloud apps/accounts folder> <deps> [checks, comma-separated]
// <deps> as for windows-cloud-sync-qa.mjs. With CRESCENT_QA_PAUSE_FILE=<file>, no browser is started while that file exists. The run's folder is left in the scratch folder.
// CRESCENT_QA_HEADLESS=1: no window is shown, for a run beside a person at the computer.
// With CRESCENT_QA_REAL_RETIREMENT=1 the service's own wait is kept: each move to Crescent Cloud after a move home then takes about half an hour.
import assert from 'node:assert/strict';
import {execFile, spawn} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {createWriteStream, existsSync} from 'node:fs';
import {access, mkdir, mkdtemp, readdir, readFile, rename, rm, writeFile} from 'node:fs/promises';
import {connect} from 'node:net';
import {join, resolve} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {promisify} from 'node:util';
import {cloudServices, devtools, nativeDriver, openEveryProfile, SYNC, testAccount} from './windows-cloud-qa-services.mjs';

const [browserArg, scratchArg, replicaArg, accountsArg, depsArg, onlyArg] = process.argv.slice(2);
if (process.platform !== 'win32' || !depsArg) {
  console.error('Usage (Windows): node tools/windows-library-move-qa.mjs <chrome.exe> <scratch folder> <crescent_hosted_replica.exe> <accounts app folder> <deps folder> [checks]');
  process.exit(2);
}
const binary = resolve(browserArg), driverBinary = resolve(replicaArg), accounts = resolve(accountsArg), deps = resolve(depsArg);
for (const path of [binary, driverBinary, join(accounts, 'src', 'index.ts'), join(deps, 'node_modules')]) await access(path);
const wanted = onlyArg?.split(',');
await mkdir(resolve(scratchArg), {recursive: true});
const dir = await mkdtemp(join(resolve(scratchArg), 'library-move-qa-'));
const at = (...parts) => join(dir, ...parts);
const run = promisify(execFile);
// (CRESCENT_QA_REAL_RETIREMENT=1 keeps the service's own wait of about half an hour before a library can move to Crescent Cloud again)
const quickRetirement = !process.env.CRESCENT_QA_REAL_RETIREMENT;
const {startWorkers, front} = await cloudServices({accounts, deps, output: at('services-output.txt'), quickRetirement, seats: true});

let workers, accountsFront, syncFront, driver;
const {account, api, make} = testAccount(() => accountsFront.origin);

const note = text => console.log('     ' + text);
const lines = async file => (await readFile(file, 'utf8').catch(() => '')).split('\n').slice(0, -1).filter(Boolean).map(line => { try { return JSON.parse(line); } catch { return {}; } });
const there = path => access(path).then(() => true, () => false);

// ---- the browsers ----

const inside = (name, file) => at(name + '-data', 'Crescent Sync QA', file);
function computer(name, spaces) {
  return {name, spaces, data: at(name + '-data'), welcome: true,
    client: {trace: inside(name, 'client-trace.jsonl'), edits: inside(name, 'client-edits.json')},
    hub: {trace: inside(name, 'hub-trace.jsonl'), edits: inside(name, 'hub-edits.json'), secrets: inside(name, 'hub-secrets.jsonl'), state: inside(name, 'hub-state.json')}};
}
const first = computer('first-pc', ['Desk']), second = computer('second-pc', ['Home']), third = computer('third-pc', ['Home']);
const sides = [first, second, third];
const moveFile = at('first-pc-move.txt'), moveTrace = moveFile + '.trace';
first.switches = ['--crescent-mac-sync-qa', '--crescent-mac-sync-qa-edits', '--crescent-phone-sync-qa', '--crescent-phone-sync-qa-secrets', '--crescent-phone-sync-qa-edits',
  '--crescent-phone-sync-qa-state', '--crescent-join-prompt-qa=allow', '--crescent-hosted-move-qa=' + moveFile];
// (--crescent-hub-move-qa: a test run's computer may then follow a Hub that listens on 127.0.0.1)
for (const pc of [second, third]) pc.switches = ['--crescent-mac-sync-qa', '--crescent-mac-sync-qa-edits', '--crescent-join-prompt-qa=allow', '--crescent-hub-move-qa=' + at(pc.name + '-hub-move.txt')];

const switches = pc => [
  ...(process.env.CRESCENT_QA_HEADLESS ? ['--headless=new'] : []), '--user-data-dir=' + pc.data, '--use-mock-keychain', '--no-default-browser-check', '--disable-background-networking', '--disable-component-update',
  '--media-router=0', '--disable-features=MediaRouter,DialMediaRouteProvider',  // (looking for cast devices opens a listener, which the firewall asks about)
  '--no-proxy-server', '--crescent-safe-browsing-proxy=off', '--host-resolver-rules=MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost',
  '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--enable-logging=stderr', '--crescent-import-source-root=' + at('no-other-browsers'),
  '--crescent-accounts-origin=' + accountsFront.origin, '--crescent-sync-origin-qa=' + syncFront.origin, ...pc.switches,
];
const environment = pc => ({...process.env, CRESCENT_CONFIG_DIR: at(pc.name + '-config')});
const running = child => child && child.exitCode === null && child.signalCode === null;

async function launch(pc) {
  const held = process.env.CRESCENT_QA_PAUSE_FILE;
  for (let told = false; held && existsSync(held); told = true) {
    if (!told) note(`waiting: ${held} exists`);
    await pause(10000);
  }
  await rm(join(pc.data, 'DevToolsActivePort'), {force: true});
  const log = createWriteStream(at(pc.name + '-output.txt'), {flags: 'a'});
  const all = !pc.welcome && !!process.env.CRESCENT_QA_HEADLESS && await openEveryProfile(pc.data);
  const child = spawn(binary, [...switches(pc), ...(pc.welcome ? ['--force-first-run'] : ['--no-first-run', ...(all ? [] : ['--profile-directory=Default'])]), 'about:blank'],
    {stdio: ['ignore', 'pipe', 'pipe'], env: environment(pc)});
  child.stdout.pipe(log, {end: false});
  child.stderr.pipe(log, {end: false});
  pc.child = child;
  pc.exited = new Promise(done => { child.once('exit', done); child.once('error', done); });
  const [port, path] = (await until(() => readFile(join(pc.data, 'DevToolsActivePort'), 'utf8').then(text => text.includes('\n') && text, () => ''), `no DevTools of ${pc.name}`)).trim().split('\n');
  pc.devtools = await devtools(`ws://127.0.0.1:${Number(port)}${path.trim()}`);
  if (pc.welcome || all) return;
  // A window of every other Profile, so that all of the library is in the browser.
  const folders = Object.keys(JSON.parse(await readFile(join(pc.data, 'Local State'), 'utf8').catch(() => '{}')).profile?.info_cache ?? {}).filter(folder => folder !== 'Default');
  for (const folder of folders) spawn(binary, [...switches(pc), '--profile-directory=' + folder, 'about:blank'], {stdio: 'ignore', env: environment(pc)});
}

// Ends all of the browser's processes at once: nothing is saved on the way out.
async function kill(pc) {
  const child = pc.child;
  if (!child) return;
  pc.child = undefined;
  pc.welcomePage = undefined;
  pc.devtools?.close();
  if (running(child)) {
    await run('taskkill', ['/PID', String(child.pid), '/T', '/F']).catch(() => {});
    await Promise.race([pc.exited, pause(10000)]);
  }
  await pause(3000);  // (its other processes let go of the folder)
}

// Closes the browser as quitting does (it saves), then ends whatever is left of its processes.
async function stop(pc) {
  if (running(pc.child) && pc.devtools) {
    await Promise.race([pc.devtools.send('Browser.close').catch(() => {}), pause(20000)]);  // (a connection that is gone never answers)
    await Promise.race([pc.exited, pause(20000)]);
  }
  await kill(pc);
}

async function until(look, why, ms = 120000) {
  const deadline = Date.now() + ms;
  for (;;) {
    for (const pc of sides) if (pc.child && !running(pc.child)) throw Error(`${pc.name} is gone (see ${at(pc.name + '-output.txt')})`);
    const found = await look();
    if (found) return found;
    if (Date.now() > deadline) throw Error(typeof why === 'function' ? await why() : why);
    await pause(500);
  }
}

async function page(pc, expression) {
  if (!pc.welcomePage) {
    const target = await until(async () => (await pc.devtools.send('Target.getTargets')).targetInfos.find(t => t.url === 'chrome://crescent-welcome/'), `${pc.name} shows no Welcome window`);
    pc.welcomePage = (await pc.devtools.send('Target.attachToTarget', {targetId: target.targetId, flatten: true})).sessionId;
  }
  const answer = await pc.devtools.send('Runtime.evaluate', {expression, returnByValue: true, userGesture: true, awaitPromise: true}, pc.welcomePage);
  assert.ok(!answer.exceptionDetails, `Welcome of ${pc.name} could not be driven: ${expression}: ${answer.exceptionDetails?.exception?.description}`);
  return answer.result.value;
}
const welcomeSays = pc => page(pc, "JSON.stringify({step: window.crescentWelcome?.step, title9: document.getElementById('title-9')?.textContent, hub: document.getElementById('hub-status')?.textContent, client: document.getElementById('client-message')?.textContent, setup: document.getElementById('setup-message')?.textContent})").catch(() => 'nothing');
const welcomeUntil = (pc, expression, why, ms) => until(() => page(pc, expression), async () => `${why}; Welcome of ${pc.name}: ${await welcomeSays(pc)}`, ms);

// The first start of a data folder is on nothing: the browser marks it as a test run's (chromium/crescent/sync_qa_folder.h), and honours no QA switch in any other.
async function seed(pc) {
  await mkdir(pc.data, {recursive: true});
  pc.welcome = false;
  await launch(pc);
  await until(() => there(inside(pc.name, 'mark')), `${pc.name} did not mark its data folder`, 60000);
  await stop(pc);
  pc.welcome = true;
  for (const file of [...Object.values(pc.client), ...Object.values(pc.hub)]) await rm(file, {force: true});
  await mkdir(at(pc.name + '-downloads'), {recursive: true});
  await mkdir(join(pc.data, 'Default'), {recursive: true});
  await writeFile(join(pc.data, 'Default', 'Preferences'), JSON.stringify({
    download: {default_directory: at(pc.name + '-downloads'), prompt_for_download: false},
    crescent: {workspace_registry: {version: 1, spaces: pc.spaces.map(name => ({id: randomUUID(), name}))}},
  }));
}

async function signIn(pc) {
  await welcomeUntil(pc, `(() => {
    const fields = document.getElementById('setup-email-fields');
    if (window.crescentWelcome?.step !== 1 || document.getElementById('setup-signin').closest('[hidden]') || fields.disabled) return false;
    document.getElementById('setup-email-address').value = ${JSON.stringify(account.email)};
    document.getElementById('setup-password').value = ${JSON.stringify(account.password)};
    document.getElementById('setup-email').requestSubmit();
    return true;
  })()`, 'no sign-in form');
}

// Welcome is over: from here the PC starts with its library in front.
async function finishWelcome(pc) {
  await stop(pc);
  const file = join(pc.data, 'Default', 'Preferences');
  const preferences = JSON.parse(await readFile(file, 'utf8'));
  preferences.crescent = {...preferences.crescent, onboarding: {...preferences.crescent?.onboarding, completed: true}};
  await writeFile(file, JSON.stringify(preferences));
  pc.welcome = false;
  await launch(pc);
}

// ---- what a library looks like ----

// Every Profile, Space, folder and pin (with the Favorites) by id, with where it is and what it says, and the order under each place. What is in the Trash is under no Profile and is left out.
function library(nodes) {
  const byId = new Map(nodes.map(node => [node.id, node]));
  const ofProfile = node => {
    for (let parent = node.parent, depth = 0; parent && depth < 16; depth++) {
      if (parent.startsWith('fav:')) return byId.has(parent.slice(4));
      const up = byId.get(parent);
      if (!up) return false;
      if (up.type === 'profile') return true;
      parent = up.parent;
    }
    return false;
  };
  let kept = nodes.filter(node => node.type === 'profile' || (['space', 'folder', 'pin'].includes(node.type) && ofProfile(node)));
  if (kept.some(node => node.pos)) kept = [...kept].sort((a, b) => (a.pos ?? '') < (b.pos ?? '') ? -1 : (a.pos ?? '') > (b.pos ?? '') ? 1 : 0);
  const rows = new Map(), order = new Map();
  for (const node of kept) {
    const pin = node.type === 'pin';
    rows.set(node.id, [node.type, node.type === 'profile' ? '' : node.parent, pin ? node.url ?? node.content?.url : node.name ?? node.meta?.name, pin ? node.title ?? node.content?.title : ''].join(' | '));
    if (node.type === 'profile') continue;
    if (!order.has(node.parent)) order.set(node.parent, []);
    order.get(node.parent).push(node.id);
  }
  return {rows, order};
}

// What differs between the library as it should be and as it is, one line each; empty when nothing does.
function differences(want, got) {
  const out = [];
  for (const [id, row] of want.rows) {
    if (!got.rows.has(id)) out.push(`missing   ${id}: ${row}`);
    else if (got.rows.get(id) !== row) out.push(`changed   ${id}: ${row}  ->  ${got.rows.get(id)}`);
  }
  for (const [id, row] of got.rows) if (!want.rows.has(id)) out.push(`not asked ${id}: ${row}`);
  for (const [parent, ids] of want.order) {
    const a = ids.filter(id => got.rows.has(id)), b = (got.order.get(parent) ?? []).filter(id => want.rows.has(id));
    if (a.join() !== b.join()) out.push(`order under ${parent}: ${a.join(', ')}  ->  ${b.join(', ')}`);
  }
  return out.map(line => '      ' + line).join('\n');
}

async function matches(read, want, what, ms = 180000) {
  let last;
  await until(async () => {
    const got = await read();
    if (!got) return false;
    last = differences(want, got);
    return !last;
  }, () => `${what}\n${last ?? '      nothing of the library was read'}`, ms);
}

// The library once `ids` are in it, which must be all that changed.
async function grown(read, want, ids, what, ms = 180000) {
  const got = await until(async () => { const got = await read(); return got && ids.every(id => got.rows.has(id)) && got; }, what, ms);
  const added = {rows: new Map(want.rows), order: new Map([...want.order])};
  for (const id of ids) {
    added.rows.set(id, got.rows.get(id));
    const parent = got.rows.get(id).split(' | ')[1];
    added.order.set(parent, [...(added.order.get(parent) ?? []), id]);
  }
  const before = {rows: got.rows, order: new Map([...got.order].map(([parent, list]) => [parent, list.filter(id => !ids.includes(id))]))};
  assert.equal(differences({rows: added.rows, order: want.order}, before), '', what + ': something else changed too');
  return got;
}

// The library as the Hub's browser has it (written while the Hub runs, when it changes).
const hubRead = async () => { try { return library(JSON.parse(await readFile(first.hub.state, 'utf8')).nodes); } catch { return undefined; } };
// The library as a joined computer's browser has it, from what it traced after line `since`.
const pcRead = (pc, since) => async () => { const nodes = (await lines(pc.client.trace)).slice(since).filter(e => e.event === 'state').at(-1)?.nodes; return nodes && library(nodes); };
const traced = async pc => (await lines(pc.client.trace)).length;

async function ask(file, edits) {
  await until(async () => !await there(file), `the last changes were not taken (${file})`);
  await writeFile(file + '.tmp', JSON.stringify(edits));
  await rename(file + '.tmp', file);
}
let profiles = [], homes = [];
const newId = (n = 0) => `${profiles[n]}_${randomUUID()}`;
const pinOp = (id, parent, path, title, n = 0) => ({op: 'create', type: 'pin', id, parent, profile: profiles[n], url: 'https://example.com/' + path, title});

// ---- the computer of the native driver that reads Crescent Cloud ----

let reader = '', readers = 0, bound;
async function cloudTree() {
  await driver.sync(reader, 'pull');
  return (await driver.call(reader, 'tree')).state.nodes;
}
// Keeps one as long as it can read; after a move home and back it cannot, and a new one is let in by the first PC, which has to be running on Crescent Cloud.
async function ensureReader() {
  if (reader && await cloudTree().then(() => true, () => false)) return;
  const name = `reader-${++readers}`;
  const identity = await driver.hosted(name, 'prepare');
  const asked = await api('POST', '/api/hosted-hub/enroll', {device: identity.device, publicKey: identity.publicKey, nonce: identity.nonce});
  assert.equal(asked.status, 200, 'the reading computer asks to join: ' + asked.text);
  const answer = await until(async () => { const got = await api('GET', '/api/hosted-hub/enroll/' + asked.json.id); assert.notEqual(got.json.state, 'refused', got.text); return got.json.state === 'ready' && got.json; },
    'the first PC never let the reading computer in', 300000);
  bound = (await api('GET', '/api/hosted-hub')).json;
  await driver.hosted(name, 'bind', bound);
  const accepted = await driver.hosted(name, 'accept', answer);
  assert.equal(accepted.complete, true, JSON.stringify(accepted));
  // (it changes nothing in a Profile it has not linked)
  for (const [i, profile] of profiles.entries()) {
    const linked = await driver.send({client: name, do: 'link', local: i ? `Profile ${i + 1}` : 'Default', profile});
    assert.equal(linked.ok, true, 'the reading computer links a Profile: ' + JSON.stringify(linked));
  }
  reader = name;
}
const cloudRead = async () => library(await cloudTree());
async function cloudAdd(id, parent, path, title) {
  await driver.sync(reader, 'pull');
  await driver.call(reader, 'command', {command: {id: 'qa-' + randomUUID(), actor: {type: 'user'}, ops: [{op: 'node.create', id, type: 'pin', parent, pos: 'z', content: {url: 'https://example.com/' + path, title}}]}});
  await driver.sync(reader);
}

// ---- the disk and the account ----

// The folders of the browser's data folder that hold a library or a part of a move, each with its files.
async function disk(pc = first) {
  const found = {};
  for (const entry of await readdir(pc.data, {withFileTypes: true})) {
    if (!entry.isDirectory() || !entry.name.startsWith('Crescent ') || entry.name === 'Crescent Sync QA') continue;
    found[entry.name] = (await readdir(join(pc.data, entry.name), {recursive: true}).catch(() => [])).sort();
  }
  return found;
}
const clientFolders = folders => Object.keys(folders).filter(name => name.startsWith('Crescent Sync Client ') && folders[name].includes('replica.sqlite'));
const retiredHubs = folders => Object.keys(folders).filter(name => name.startsWith('Crescent Retired Hub ') && !name.endsWith(' records'));
const leftovers = folders => Object.keys(folders).filter(name => name.startsWith('Crescent Move Staging') || name.startsWith('Crescent Sync.staged'));
const answers = port => new Promise(done => {
  const socket = connect({host: '127.0.0.1', port}, () => { socket.destroy(); done(true); });
  socket.on('error', () => done(false));
  socket.setTimeout(2000, () => { socket.destroy(); done(false); });
});
const ports = new Set();
async function hubListening() {
  for (const name of Object.keys(await disk())) {
    if (name !== 'Crescent Sync' && !name.startsWith('Crescent Retired Hub ')) continue;
    const port = Number(await readFile(join(first.data, name, 'port'), 'utf8').catch(() => ''));
    if (port) ports.add(port);
  }
  for (const port of ports) if (await answers(port)) return port;
  return 0;
}
const hosting = async () => (await workers.database.prepare('SELECT hosting FROM personalHub WHERE userId=?').bind(account.id).first())?.hosting;

// Looks, while a move runs, for two live copies on the first PC: a Hub that answers while the pairing with Crescent Cloud is in place.
const twice = [];
function watchCopies() {
  let over = false;
  const looking = (async () => {
    while (!over) {
      try {
        const port = await hubListening();
        const client = port && clientFolders(await disk())[0];
        const enabled = client && await there(join(first.data, 'Crescent Sync', 'enabled'));
        if (client) twice.push(`${new Date().toISOString()} a Hub answers on ${port} (enabled: ${enabled}) while "${client}" is in place; last state ${JSON.stringify((await lines(moveTrace)).filter(e => e.event === 'state').at(-1))}`);
      } catch {}  // (a folder renamed under the look)
      await pause(250);
    }
  })();
  return async () => { over = true; await looking; };
}

// ---- the move ----

const mark = async () => (await lines(moveTrace)).length;
const lastState = async since => (await lines(moveTrace)).slice(since).filter(e => e.event === 'state').at(-1);
const story = async since => (await lines(moveTrace)).slice(since).map(e => e.event === 'refused' ? `refused:${e.code}` : `${e.state}${e.problem ? '/' + e.problem : ''}${e.role === 'taking' ? '(taking)' : ''}`)
  .filter((word, i, all) => word !== all[i - 1]).join(' > ');
async function say(word) {
  await until(async () => !await there(moveFile), 'the browser did not read the last word about the move', 90000);
  await writeFile(moveFile + '.tmp', word + '\n');
  await rename(moveFile + '.tmp', moveFile);
}
// Follows a move until `look` finds something, saving the new Recovery Kit if one is asked for. It never asks to try again: a move has to go on by itself.
const over = ['done', 'cancelled', 'failed'];
const saved = new Set();
async function follow(since, look, why, ms) {
  return until(async () => {
    const events = (await lines(moveTrace)).slice(since);
    const refused = events.find(e => e.event === 'refused');
    assert.ok(!refused, `the move was refused: ${refused?.code}`);
    const last = events.filter(e => e.event === 'state').at(-1);
    if (last?.state === 'kit' && !saved.has(last.moveId)) { saved.add(last.moveId); await say('kitsaved'); }
    return look(last);
  }, async () => `${why}: ${await story(since)}`, ms);
}
async function ending(since, ms = quickRetirement ? 900000 : 2700000) {
  const started = Date.now();
  const state = await follow(since, last => over.includes(last?.state) && last.state, `the move did not end in ${Math.round(ms / 1000)} s`, ms);
  return {state, seconds: Math.round((Date.now() - started) / 1000)};
}
// The held request once the move has made it; undefined when the move ended without making it.
async function reach(move, hold) {
  let made;
  hold.arrived.then(request => { made = request; });
  await follow(move.since, last => made || over.includes(last?.state), 'the move neither made the request nor ended', 300000);
  return made;
}
// What the person does with the card of a move that is over.
async function dismiss() {
  const since = await mark();
  await say('dismiss');
  await until(async () => (await lastState(since))?.state === 'idle', 'the card of the move did not go away', 60000);
}

// Asks for a move: everything read afterwards is what was traced from here on.
async function begin(direction) {
  const since = await mark(), trace = await traced(first), folders = await disk();
  if (direction === 'home') await rm(first.hub.state, {force: true});
  await say(direction);
  return {direction, since, trace, folders};
}

// ---- where the library is ----

let want;  // the library as it should be

// The library is on Crescent Cloud, and nowhere else is it live.
async function stillOnCloud(trace) {
  await until(async () => await hosting() === 'cloud', async () => `the account does not say Crescent Cloud: ${await hosting()}`);
  const folders = await disk();
  const shown = JSON.stringify(folders);
  assert.ok(!folders['Crescent Sync']?.includes('hub.sqlite'), 'a Hub folder is still in place: ' + shown);
  assert.equal(clientFolders(folders).length, 1, 'no pairing with Crescent Cloud in place: ' + shown);
  assert.equal(await hubListening(), 0, 'a Hub still answers');
  await matches(pcRead(first, trace), want, 'the first PC differs on Crescent Cloud');
  await ensureReader();
  await matches(cloudRead, want, 'what Crescent Cloud holds differs from the library the Hub had');
}

const passing = /-(wal|shm|journal)$|^enabled$|^move-store$/;
// After a move to Crescent Cloud.
async function onCloud(move) {
  await until(async () => await hosting() === 'cloud', async () => `the account does not say Crescent Cloud: ${await hosting()}`);
  const folders = await disk();
  const shown = JSON.stringify(folders);
  assert.ok(!folders['Crescent Sync']?.includes('hub.sqlite'), 'a Hub folder is still in place: ' + shown);
  const retired = retiredHubs(folders).filter(name => !(name in move.folders));
  assert.equal(retired.length, 1, 'the old Hub folder was not set aside once: ' + shown);
  // (but for a database's passing files and the mark that starts the Hub with the browser, which stopping it takes away)
  const gone = (move.folders['Crescent Sync'] ?? []).filter(file => !passing.test(file) && !folders[retired[0]].includes(file));
  assert.deepEqual(gone, [], `files of the Hub are not in the folder set aside: ${shown}`);
  assert.deepEqual(leftovers(folders), [], 'parts of the move were left: ' + shown);
  await stillOnCloud(move.trace);
}

// After a move home, or one to Crescent Cloud that did not happen: the Hub folder is live, and takes a change.
async function onHub(label) {
  await until(async () => await hosting() === 'personal', async () => `the account does not say the library is on a computer: ${await hosting()}`);
  await until(async () => (await disk())['Crescent Sync']?.includes('enabled'), async () => 'the Hub folder is not live: ' + JSON.stringify(await disk()));
  const folders = await disk();
  const shown = JSON.stringify(folders);
  assert.ok(folders['Crescent Sync'].includes('hub.sqlite'), 'no Hub database: ' + shown);
  assert.deepEqual(clientFolders(folders), [], 'the pairing with Crescent Cloud is still in place: ' + shown);
  assert.deepEqual(leftovers(folders), [], 'parts of the move were left: ' + shown);
  await until(hubListening, 'the Hub does not answer', 90000);
  // (the state file is written when the library changes, so a change asks for it)
  const one = newId();
  await rm(first.hub.state, {force: true});
  // After a forced end the browser first brings its pins and windows back (profile_restoring.h) and changes nothing in such a Profile meanwhile; the test hook drops a change it cannot make, so it is
  // asked again until the library has it.
  await until(async () => {
    await ask(first.hub.edits, [pinOp(one, homes[0], 'on-the-hub/' + label, 'On the Hub: ' + label)]);
    return until(async () => (await hubRead())?.rows.has(one), 'not yet', 30000).catch(() => false);
  }, `the Hub took no change (${label})`);
  want = await grown(hubRead, want, [one], `the Hub differs (${label})`);
}

async function plainMove(direction) {
  const move = await begin(direction);
  const end = await ending(move.since);
  note(`${direction}: ${end.state} after ${end.seconds} s (${await story(move.since)})`);
  assert.equal(end.state, 'done');
  return move;
}
// Moves and checks the other side, and dismisses the card.
async function toCloud() {
  const move = await plainMove('upload');
  await onCloud(move);
  await dismiss();
}
async function toHome(label) {
  await plainMove('home');
  await onHub(label);
  await dismiss();
}

// ---- the checks ----

let failed = false;
async function check(name, body) {
  if (failed) return;
  const started = Date.now();
  try {
    await body();
    console.log(`PASS ${name} (${Math.round((Date.now() - started) / 1000)} s)`);
  } catch (error) {
    failed = true;
    process.exitCode = 1;
    console.log(`FAIL ${name}: ${error.message}`);
    note('the move, as traced: ' + (await story(0)).slice(-600));
    note('the account: hosting ' + await hosting().catch(() => '?'));
    for (const pc of sides) if (await there(pc.data)) note(`folders of ${pc.name}: ` + JSON.stringify(await disk(pc).catch(() => '?')));
    for (const [server, one] of [['accounts', accountsFront], ['sync', syncFront]]) note(`last requests to ${server}: ` + (one?.log.slice(-15).join(', ') ?? ''));
  }
}
const scenario = async (key, name, body) => { if (!wanted || wanted.includes(key)) await check(name, body); };

// A second or third PC signs in, is asked for a code of the Hub, and is let in by the Hub's question.
async function join_(pc) {
  await seed(pc);
  await launch(pc);
  await signIn(pc);
  await welcomeUntil(pc, "!document.getElementById('pair-code').hidden", 'Welcome asked for no pairing code', 180000);
  const secrets = (await lines(first.hub.secrets)).length, events = (await lines(first.hub.trace)).length;
  await ask(first.hub.edits, [{op: 'pair'}]);
  const url = await until(async () => (await lines(first.hub.secrets)).slice(secrets).find(e => e.event === 'pairing-url')?.url, 'the Hub made no code');
  await page(pc, `document.getElementById('pair-code-text').value = ${JSON.stringify(url)}; document.getElementById('pair-code').requestSubmit(); true`);
  await until(async () => (await lines(first.hub.trace)).slice(events).some(e => e.event === 'join-prompt' && e.made === 1), async () => `the Hub never allowed ${pc.name}; ${await welcomeSays(pc)}`, 180000);
  await until(async () => (await pcRead(pc, 0)())?.rows.has(homes[0]), async () => `the library did not arrive on ${pc.name}; ${await welcomeSays(pc)}`, 240000);
  await finishWelcome(pc);
  const since = await traced(pc);
  await matches(pcRead(pc, since), want, `${pc.name} differs from the Hub after joining it`, 240000);
}

let joined = false;
async function setup() {
  await check('the services start, with a made-up account', async () => {
    workers = await startWorkers();
    accountsFront = front((url, init) => workers.accountsWorker.fetch(accountsFront.origin + url, init));
    syncFront = front((url, init) => workers.mf.dispatchFetch(SYNC + url, init), (url, init) => workers.mf.dispatchFetch(SYNC + url, init));
    await accountsFront.open();
    await syncFront.open();
    await make(workers.database);
    // (the stand-in for signing in as a computer does; after the device flow above, which records its own)
    await workers.database.prepare('CREATE TRIGGER qaComputerSession AFTER INSERT ON session BEGIN INSERT OR IGNORE INTO desktopSession(sessionId, userId, createdAt) VALUES (NEW.id, NEW.userId, ' + Date.now() + '); END').run();
    driver = nativeDriver(driverBinary, at('driver-output.txt'), workers.mf);
  });

  await check('the first PC signs in on Welcome and becomes the Hub', async () => {
    await mkdir(at('no-other-browsers'), {recursive: true});
    await seed(first);
    await launch(first);
    await signIn(first);
    await welcomeUntil(first, 'window.crescentWelcome?.step === 9', 'Welcome did not offer the Hub', 120000);
    await welcomeUntil(first, "!!document.getElementById('plan-go-free') && !document.getElementById('plan-go-free').disabled && !document.getElementById('use-devices').hidden", 'no free way to become the Hub', 120000);
    await page(first, "document.getElementById('devices-panel').hidden && document.getElementById('use-devices').click(); true");
    await page(first, "document.getElementById('plan-go-free').click(); true");
    await welcomeUntil(first, "window.crescentWelcome?.step === 10 && !document.getElementById('kit-continue').disabled", 'no Recovery Kit step', 180000);
    // Continue saves the Kit into the Profile's download folder (the run's own) and confirms it.
    await page(first, "document.getElementById('kit-continue').click(); true");
    await welcomeUntil(first, 'window.crescentWelcome?.step !== 10', 'Continue did not confirm the Recovery Kit');
    assert.equal((await readdir(at(first.name + '-downloads'))).length, 1, 'the Recovery Kit is not in the download folder of the run');
    await finishWelcome(first);
    await until(() => there(first.hub.state), 'the Hub wrote no state after a restart');
  });

  await check('the Hub has two Profiles with Spaces, folders, pins and Favorites', async () => {
    const state = async () => { try { return JSON.parse(await readFile(first.hub.state, 'utf8')).nodes; } catch { return []; } };
    const begun = await until(async () => { const nodes = await state(); return nodes.some(n => n.type === 'space') && nodes; }, 'the Hub never showed its Space');
    homes = [begun.find(n => n.type === 'space').id];
    profiles = [begun.find(n => n.type === 'space').parent];
    await ask(first.hub.edits, [{op: 'new-profile'}]);
    const two = await until(async () => { const nodes = await state(); return nodes.filter(n => n.type === 'profile').length === 2 && nodes.some(n => n.type === 'space' && n.parent !== profiles[0]) && nodes; }, 'the Hub never had a second Profile');
    profiles.push(two.find(n => n.type === 'profile' && n.id !== profiles[0]).id);
    homes.push(two.find(n => n.type === 'space' && n.parent === profiles[1]).id);
    const made = [];
    const add = (n, type, parent, more) => { const id = newId(n); made.push({id, op: {op: 'create', type, id, parent, profile: profiles[n], ...more}}); return id; };
    for (const n of [0, 1]) {
      const reading = add(n, 'space', profiles[n], {name: `Reading ${n + 1} — Lesen ✓`});
      const folder = add(n, 'folder', homes[n], {name: `Recipes ${n + 1}`});
      const nested = add(n, 'folder', folder, {name: 'Soups'});
      for (const [place, count] of [[homes[n], 8], [reading, 5], [folder, 4], [nested, 3], ['fav:' + profiles[n], 3]]) {
        for (let i = 0; i < count; i++) add(n, 'pin', place, {url: `https://example.com/${n}/${made.length}?q=a%20b#part`, title: `Pin ${made.length} "quoted", ünï`});
      }
    }
    await ask(first.hub.edits, made.map(one => one.op));
    await until(async () => { const got = await hubRead(); return got && made.every(one => got.rows.has(one.id)); },
      async () => { const got = await hubRead(); return 'the Hub did not take: ' + JSON.stringify(made.filter(one => !got?.rows.has(one.id)).map(one => one.op)); });
    await pause(5000);
    want = await hubRead();
    note(`${want.rows.size} Profiles, Spaces, folders and pins`);
  });

  await check('the accounts service is told the first PC is a Windows computer', async () => {
    const rows = await until(async () => { const got = (await workers.database.prepare('SELECT * FROM accountComputer WHERE userId=?').bind(account.id).all()).results; return got.length && got; },
      'no computer was ever reported', 420000);
    note('accountComputer: ' + JSON.stringify(rows.map(({platform, name}) => ({platform, name}))));
    assert.deepEqual(rows.map(row => row.platform), ['windows']);
  });

  await check('a second PC signs in and joins the Hub with a code', async () => {
    await join_(second);
    joined = true;
  });

  // The preview's plan covers two devices; this run has the Hub, two PCs and the computers that read Crescent Cloud.
  if (!failed) {
    await workers.database.prepare(`INSERT INTO hostedGrant(userId,revision,plan,interval,state,paidThrough,source) VALUES(?1,1,'cloud-plus','month','active',?2,'operator')
      ON CONFLICT(userId) DO UPDATE SET plan='cloud-plus', state='active', paidThrough=?2, revision=revision+1`).bind(account.id, Date.now() + 30 * 86400_000).run();
  }
}

async function cancel() {
  await scenario('cancel', 'an upload cancelled leaves the Hub as it was', async () => {
    const hold = syncFront.hold((method, path) => method === 'POST' && path.endsWith('/v2/hosting/prepare'));
    const move = await begin('upload');
    assert.ok(await reach(move, hold), `the upload never reached the sync service: ${await story(move.since)}`);
    await say('cancel');
    await pause(3000);
    hold.release();
    const end = await ending(move.since);
    note(`${end.state} after ${end.seconds} s (${await story(move.since)})`);
    assert.equal(end.state, 'cancelled');
    await onHub('after a cancelled upload');
    assert.deepEqual(retiredHubs(await disk()), retiredHubs(move.folders), 'a Hub folder was set aside by a cancelled move');
    await dismiss();
    if (joined) await matches(pcRead(second, await traced(second)), want, 'the second PC differs after the cancelled upload', 240000);
  });
}

async function upload() {
  await scenario('upload', 'the library moves to Crescent Cloud, the Hub folder is set aside, and edits go on syncing', async () => {
    const move = await plainMove('upload');
    await onCloud(move);
    const here = newId(), away = newId(1);
    await ask(first.client.edits, [pinOp(here, homes[0], 'after-upload', 'Made on the PC after the upload')]);
    want = await grown(cloudRead, want, [here], 'a pin made on the PC did not reach Crescent Cloud', 240000);
    await cloudAdd(away, homes[1], 'from-the-cloud', 'Made elsewhere while on Crescent Cloud');
    want = await grown(pcRead(first, move.trace), want, [away], 'a pin made elsewhere did not reach the first PC', 240000);
    await dismiss();
  });

  await scenario('follow', 'the second PC follows the library to Crescent Cloud', async () => {
    assert.ok(joined, 'the second PC did not join');
    if (await hosting() !== 'cloud') await toCloud();
    const since = await traced(second), from = syncFront.log.length;
    const follows = () => matches(pcRead(second, since), want, 'the second PC did not follow to Crescent Cloud', 240000);
    const one = newId();
    await ask(first.client.edits, [pinOp(one, homes[0], 'to-follow', 'For the second PC to follow')]);
    want = await grown(cloudRead, want, [one], 'a pin made on the first PC did not reach Crescent Cloud', 240000);
    await follows().catch(async () => {
      note('not by itself in 4 minutes; started again');
      await stop(second);
      await launch(second);
      await follows();
    });
    note('requests since: ' + [...new Set(syncFront.log.slice(from).map(line => line.replace(/\/v2\/vaults\/[^/]+/, '')))].slice(0, 12).join(', '));
    const back = newId();
    await ask(second.client.edits, [pinOp(back, homes[0], 'from-second', 'From the second PC on Crescent Cloud')]);
    want = await grown(cloudRead, want, [back], 'a pin made on the second PC did not reach Crescent Cloud', 240000);
  });
}

async function home() {
  await scenario('home', 'the library moves home with what changed on the Cloud, and a third PC that joins the Hub gets all of it', async () => {
    if (await hosting() !== 'cloud') await toCloud();
    await ensureReader();
    const away = newId(), trace = await traced(first);
    await cloudAdd(away, homes[0], 'before-home', 'Made elsewhere before the move home');
    want = await grown(pcRead(first, trace), want, [away], 'it did not reach the first PC', 240000);
    const move = await plainMove('home');
    await onHub('after the move home');
    await dismiss();
    const folders = await disk();
    assert.ok(Object.keys(folders).some(name => name.startsWith('Crescent Retired Client ') && !(name in move.folders)), 'the pairing was not set aside: ' + JSON.stringify(folders));
    // What the Hub's database holds, as a computer that has nothing gets it.
    await join_(third);
    await stop(third);
    // Crescent Cloud is no second live copy: what a computer writes to it now must not be taken.
    const late = newId();
    const taken = await cloudAdd(late, homes[0], 'too-late', 'Written to Crescent Cloud after the move home').then(() => true, error => {
      note('a write to Crescent Cloud after the move home was refused: ' + error.message.split('\n')[0]);
      if (!error.message.startsWith(reader + ' pull')) reader = '';  // (it keeps the change to send: not one to read with again)
      return false;
    });
    assert.equal(taken, false, 'Crescent Cloud still takes changes after the library moved home');
  });

  await scenario('home', 'the second PC after the move home', async () => {
    if (!joined) return note('the second PC did not join');
    const one = newId(), since = await traced(second);
    await ask(first.hub.edits, [pinOp(one, homes[0], 'for-second-at-home', 'For the second PC, on the Hub again')]);
    want = await grown(hubRead, want, [one], 'the Hub did not take a pin');
    const got = await matches(pcRead(second, since), want, 'it did not come', 120000).then(() => '', error => error.message);
    note(got ? 'the second PC did not find the Hub again in 2 minutes (a test Hub listens on 127.0.0.1 only and is announced nowhere): not judged' : 'the second PC is in step with the Hub again');
  });

  await scenario('cancel', 'a move home cancelled leaves the library on Crescent Cloud', async () => {
    if (await hosting() !== 'cloud') await toCloud();
    const hold = syncFront.hold((method, path) => method === 'POST' && path.endsWith('/v2/hosting/pause'));
    const move = await begin('home');
    assert.ok(await reach(move, hold), `the move never asked the sync service to stand still: ${await story(move.since)}`);
    await say('cancel');
    await pause(3000);
    hold.release();
    const end = await ending(move.since);
    note(`${end.state} after ${end.seconds} s (${await story(move.since)})`);
    assert.equal(end.state, 'cancelled');
    assert.equal(await hosting(), 'cloud');
    assert.equal(clientFolders(await disk()).length, 1, 'the pairing is gone: ' + JSON.stringify(await disk()));
    assert.equal(await hubListening(), 0, 'a Hub runs after a cancelled move home');
    const one = newId(), trace = await traced(first);
    await ask(first.client.edits, [pinOp(one, homes[0], 'after-cancel-home', 'After a cancelled move home')]);
    await ensureReader();
    want = await grown(cloudRead, want, [one], 'the PC does not sync after a cancelled move home', 240000);
    await matches(pcRead(first, trace), want, 'the first PC differs after a cancelled move home');
    await dismiss();
    await toHome('after the cancelled one');
  });
}

// The requests of a move at which it is cut, each with the state it then is in.
const sync = (path, after) => ({server: () => syncFront, match: (method, requested) => method !== 'GET' && requested.endsWith(path), after, what: `${path}, ${after ? 'its answer not yet here' : 'not yet at the service'}`});
const commit = after => ({server: () => accountsFront, match: (method, requested, body) => method === 'POST' && requested === '/api/hosted-hub/move' && body.includes('"commit"'), after,
  what: `the accounts service's commit, ${after ? 'its answer not yet here' : 'not yet at the service'}`});
const cuts = {
  upload: [sync('/v2/hosting/prepare', false), sync('/v2/hosting/activate', false), sync('/v2/hosting/activate', true), commit(false), commit(true), sync('/v2/hosting/acknowledge', false)],
  home: [sync('/v2/hosting/pause', true), sync('/v2/hosting/switch', false), sync('/v2/hosting/switch', true), commit(false), commit(true), sync('/v2/hosting/acknowledge', false)],
};

async function killed(direction, cut) {
  const hold = cut.server().hold(cut.match, {after: cut.after});
  const move = await begin(direction);
  if (!await reach(move, hold)) {
    hold.release();
    note(`${direction}: no ${cut.what}; not cut there (${await story(move.since)})`);
  } else {
    await pause(1500);
    const then = await lastState(move.since);
    await kill(first);
    hold.drop();
    await launch(first);
    note(`${direction}: ended by force at ${cut.what}, state ${then?.state}${then?.role ? ' (' + then.role + ')' : ''}`);
  }
  const end = await ending(move.since);
  note(`  ${end.state} ${end.seconds} s later, by itself (${await story(move.since)})`);
  // However it ended, the library is whole on the side it ended on.
  const moved = end.state === 'done';
  if (direction === 'upload' && moved) await onCloud(move);
  else if (direction === 'home' && !moved) await stillOnCloud(move.trace);
  else await onHub(`ended by force in a move ${direction}`);
  await dismiss();
  return moved;
}

async function kills() {
  for (let i = 0; i < cuts.upload.length; i++) {
    for (const direction of ['upload', 'home']) {
      const cut = cuts[direction][i];
      await scenario('kill', `a move ${direction === 'upload' ? 'to Crescent Cloud' : 'home'} ended by force at ${cut.what}`, async () => {
        const from = direction === 'upload' ? 'personal' : 'cloud';
        if (await hosting() !== from) await (direction === 'upload' ? toHome('before the next cut') : toCloud());
        const stopWatching = watchCopies();
        try {
          if (!await killed(direction, cut)) note('  it did not move; the library is checked where it stayed');
        } finally { await stopWatching(); }
      });
    }
  }
}

// Another program holds a file open with nobody allowed to delete or rename it, until release().
async function holdOpen(file) {
  if (!await there(file)) await writeFile(file, 'held open by the check');
  const child = spawn('powershell.exe', ['-NoProfile', '-NonInteractive', '-Command',
    "$f = [System.IO.File]::Open($env:QA_HELD, 'Open', 'Read', 'None'); [Console]::Out.WriteLine('held'); [Console]::Out.Flush(); $null = [Console]::In.ReadLine(); $f.Close()"],
    {env: {...process.env, QA_HELD: file}, stdio: ['pipe', 'pipe', 'inherit']});
  const exited = new Promise(done => child.once('exit', done));
  holders.add(child);
  await Promise.race([new Promise(done => child.stdout.once('data', done)), exited.then(() => { throw Error('the file could not be held: ' + file); })]);
  return async () => { child.stdin.end('\n'); await exited; holders.delete(child); };
}
const holders = new Set();

// The move stops at the folder it cannot rename, stays stopped with every file under one name, and ends once the file is let go.
async function waitsFor(move, folder, before, release, {restart = false} = {}) {
  const kept = before.filter(file => !passing.test(file));
  const stuck = () => until(async () => { const last = await lastState(move.since); return last?.problem === 'store' && last; }, async () => `the move did not say it waits: ${await story(move.since)}`, 300000);
  const last = await stuck();
  await pause(20000);  // (several tries)
  const holds = async () => {
    const folders = await disk();
    const files = kept.filter(file => !folders[folder]?.includes(file));
    assert.deepEqual(files, [], `half moved: files left "${folder}" while it was held: ${JSON.stringify(folders)}`);
    return folders;
  };
  note(`waits in state ${last.state}/${last.problem}: ${JSON.stringify(Object.keys(await holds()))}`);
  assert.equal(await hubListening(), 0, 'a Hub answers while the move waits');
  await pause(15000);
  await holds();
  if (restart) {
    await kill(first);
    const since = await mark();
    await launch(first);
    await until(async () => (await lastState(since))?.problem === 'store', async () => `after a restart it does not wait: ${await story(since)}`, 180000);
    await holds();
    note('ended by force while waiting and started again: still waits, nothing moved');
  }
  await release();
  const end = await ending(move.since, 180000);
  note(`${end.state} ${end.seconds} s after the file was let go`);
  assert.equal(end.state, 'done');
}

async function held() {
  await scenario('held', 'an upload whose Hub folder cannot be renamed waits, also across a restart, and goes on', async () => {
    if (await hosting() !== 'personal') await toHome('before the held upload');
    const release = await holdOpen(join(first.data, 'Crescent Sync', 'qa-held.txt'));
    const stopWatching = watchCopies();
    try {
      const move = await begin('upload');
      await waitsFor(move, 'Crescent Sync', move.folders['Crescent Sync'], release, {restart: true});
      await onCloud(move);
      await dismiss();
    } finally { await stopWatching(); }
  });

  await scenario('held', 'a move home whose pairing folder cannot be renamed waits and goes on', async () => {
    if (await hosting() !== 'cloud') await toCloud();
    const [client] = clientFolders(await disk());
    const release = await holdOpen(join(first.data, client, 'qa-held.txt'));
    const stopWatching = watchCopies();
    try {
      const move = await begin('home');
      await waitsFor(move, client, move.folders[client], release);
      await onHub('after the held pairing folder');
      await dismiss();
    } finally { await stopWatching(); }
  });

  await scenario('held', 'a move home whose staged Hub folder cannot be renamed waits and goes on', async () => {
    if (await hosting() !== 'cloud') await toCloud();
    const hold = syncFront.hold((method, path) => method === 'POST' && path.endsWith('/v2/hosting/switch'));
    const stopWatching = watchCopies();
    try {
      const move = await begin('home');
      assert.ok(await reach(move, hold), `the move never asked to switch: ${await story(move.since)}`);
      const staged = Object.keys(await disk()).find(name => name.startsWith('Crescent Sync.staged-'));
      assert.ok(staged, 'no staged Hub folder before the switch: ' + JSON.stringify(await disk()));
      const release = await holdOpen(join(first.data, staged, 'qa-held.txt'));
      const before = (await disk())[staged];
      hold.release();
      await waitsFor(move, staged, before, release);
      await onHub('after the held staged folder');
      await dismiss();
    } finally { hold.release(); await stopWatching(); }
  });
}

// The services go away while the request is held, an edit is made, and they come back.
async function away(direction, cut) {
  const hold = cut.server().hold(cut.match, {after: cut.after});
  const move = await begin(direction);
  assert.ok(await reach(move, hold), `the move never made the request: ${await story(move.since)}`);
  await accountsFront.close();
  await syncFront.close();
  hold.drop();
  await pause(15000);
  // What the person changes while the move cannot go on.
  const one = newId();
  const fromHub = direction === 'upload';
  const file = fromHub ? first.hub.edits : first.client.edits;
  await ask(file, [pinOp(one, homes[0], `meanwhile/${direction}/${cut.after}`, `Made while the services were gone (${direction})`)]);
  const taken = await until(async () => !await there(file), 'not taken', 30000).then(() => true, () => false);
  if (!taken) await rm(file, {force: true});
  note(taken ? 'an edit was made meanwhile' : 'the browser took no edit meanwhile (the test hook waits for the move)');
  await pause(45000);
  const then = await lastState(move.since);
  note(`without the services: ${then?.state}/${then?.problem}`);
  assert.ok(!['done', 'failed'].includes(then?.state), 'the move ended without the services: ' + await story(move.since));
  await accountsFront.open();
  await syncFront.open();
  const end = await ending(move.since);
  note(`${end.state} ${end.seconds} s after they came back (${await story(move.since)})`);
  assert.equal(end.state, 'done');
  // It must be where the library now is, and nothing else may have changed (after a move home: looked for below).
  if (taken && fromHub) {
    await ensureReader();
    want = await grown(cloudRead, want, [one], 'what was changed during the upload did not reach Crescent Cloud', 300000);
  }
  if (direction === 'upload') await onCloud(move);
  else {
    await rm(first.hub.state, {force: true});
    const extra = newId();
    await ask(first.hub.edits, [pinOp(extra, homes[0], 'after-services/' + cut.after, 'After the services came back')]);
    want = await grown(hubRead, want, taken ? [one, extra] : [extra], 'the Hub differs after the services came back');
    await onHub('after the services came back ' + cut.after);
  }
  await dismiss();
}

async function services() {
  const runs = [['upload', sync('/v2/hosting/prepare', false)], ['home', sync('/v2/hosting/pause', true)], ['upload', sync('/v2/hosting/activate', true)], ['home', sync('/v2/hosting/switch', true)]];
  for (const [direction, cut] of runs) {
    await scenario('services', `the services gone during a move ${direction === 'upload' ? 'to Crescent Cloud' : 'home'} at ${cut.what}, and back`, async () => {
      const from = direction === 'upload' ? 'personal' : 'cloud';
      if (await hosting() !== from) await (direction === 'upload' ? toHome('before the services go') : toCloud());
      const stopWatching = watchCopies();
      try { await away(direction, cut); } finally {
        await stopWatching();
        await accountsFront.open().catch(() => {});
        await syncFront.open().catch(() => {});
      }
    });
  }
}

let closing;
const close = () => closing ??= (async () => {
  await Promise.all(sides.map(stop));
  for (const child of holders) child.kill();
  driver?.child.kill();
  await accountsFront?.close();
  await syncFront?.close();
  await workers?.mf.dispose();
})();
for (const signal of ['SIGINT', 'SIGTERM', 'SIGBREAK']) process.on(signal, () => close().finally(() => process.exit(130)));

console.log('Run folder: ' + dir);
try {
  await setup();
  await cancel();
  await upload();
  await home();
  await kills();
  await held();
  await services();
  if (twice.length) console.log(`     two live copies were seen ${twice.length} times:\n       ` + [...twice.slice(0, 5), ...twice.slice(-3)].join('\n       '));
  if (twice.length) process.exitCode = 1;
  if (!process.exitCode) console.log('WINDOWS_LIBRARY_MOVE_QA_PASS');
} catch (error) {
  process.exitCode = 1;
  console.log('FAIL ' + error.stack);
} finally {
  await close();
}
