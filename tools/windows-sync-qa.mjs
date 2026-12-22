// Copyright 2026 Crescent Authors. MIT License.
// Windows only. Two real browsers on one computer keep one library in step: a Hub and a computer that joins it, over 127.0.0.1 (the Hub of a test run listens nowhere else, so Windows Firewall has nothing to
// ask). No account and no account server: every host name resolves to nothing, and both browsers get a data folder and a config folder of their own under the scratch folder (never the person's). A build that is not official only: the switches this
// drives are compiled into no other (chromium/crescent/sync_qa_run.h, phone_sync_qa.h, mac_sync.h). Each data folder is first started empty, so that the browser marks it as a test run's
// (sync_qa_folder.h); the run's files are in "Crescent Sync QA" inside it, by names the browser chooses.
// What it checks:
//   1. the Hub turns sync on, a second computer asks with a code made for it, the question window opens on the Hub and is answered (--crescent-join-prompt-qa=allow);
//   2. the joined computer gets the Hub's Spaces and pins, and the Hub knows it as a Windows computer;
//   3. a pin added on either side arrives on the other; a rename and a removal, each way; a new Space on each side;
//   4. both browsers quit and started again are still in step;
//   5. with the Hub gone for a while, what the joined computer changes meanwhile arrives when the Hub is back.
// Usage: node tools/windows-sync-qa.mjs <chrome.exe> <scratch folder>
// The run's folder is left in the scratch folder, with each side's traces and the browsers' output.
import {execFile, spawn} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {createWriteStream} from 'node:fs';
import {access, mkdir, mkdtemp, readFile, rename, rm, writeFile} from 'node:fs/promises';
import {join, resolve} from 'node:path';
import {setTimeout as pause} from 'node:timers/promises';
import {promisify} from 'node:util';

if (process.platform !== 'win32' || !process.argv[2] || !process.argv[3]) {
  console.error('Usage (Windows): node tools/windows-sync-qa.mjs <chrome.exe> <scratch folder>');
  process.exit(2);
}
const binary = resolve(process.argv[2]);
await access(binary);
await mkdir(resolve(process.argv[3]), {recursive: true});
const dir = await mkdtemp(join(resolve(process.argv[3]), 'sync-qa-'));
const at = (...parts) => join(dir, ...parts);
const inHub = name => at('hub-data', 'Crescent Sync QA', name), inClient = name => at('client-data', 'Crescent Sync QA', name);
const files = {
  hubTrace: inHub('hub-trace.jsonl'), secrets: inHub('hub-secrets.jsonl'), hubEdits: inHub('hub-edits.json'), hubState: inHub('hub-state.json'),
  code: inClient('join-code.txt'), clientTrace: inClient('client-trace.jsonl'), clientEdits: inClient('client-edits.json'),
};
const run = promisify(execFile);

const sides = {
  hub: {
    name: 'hub', data: at('hub-data'), space: 'Home',
    switches: ['--crescent-phone-sync-qa', '--crescent-phone-sync-qa-secrets', '--crescent-phone-sync-qa-edits', '--crescent-phone-sync-qa-state', '--crescent-join-prompt-qa=allow'],
  },
  client: {
    name: 'client', data: at('client-data'), space: 'Space 1',
    switches: ['--crescent-join-hub-qa', '--crescent-join-hub-qa-pair', '--crescent-mac-sync-qa', '--crescent-mac-sync-qa-edits'],
  },
};

async function seed(side) {
  await mkdir(join(side.data, 'Default'), {recursive: true});
  // Setup is done (no Welcome window in front), and the Profile has the one Space a new one starts with.
  await writeFile(join(side.data, 'Default', 'Preferences'),
    JSON.stringify({crescent: {onboarding: {completed: true}, workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: side.space}]}}}));
}

async function start(side) {
  await rm(join(side.data, 'DevToolsActivePort'), {force: true});
  const log = createWriteStream(at(side.name + '-output.txt'), {flags: 'a'});
  const child = spawn(binary, [
    '--user-data-dir=' + side.data, '--use-mock-keychain', '--no-first-run', '--no-default-browser-check', '--disable-background-networking', '--disable-component-update',
    '--media-router=0', '--disable-features=MediaRouter,DialMediaRouteProvider',  // (looking for cast devices opens a listener, which the firewall asks about)
    '--crescent-safe-browsing-proxy=off', '--host-resolver-rules=MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost', '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1',
    '--enable-logging=stderr', ...side.switches, 'about:blank',
  ], {stdio: ['ignore', 'pipe', 'pipe'], env: {...process.env, CRESCENT_CONFIG_DIR: at(side.name + '-config')}});
  child.stdout.pipe(log, {end: false});
  child.stderr.pipe(log, {end: false});
  side.child = child;
  side.exited = new Promise(done => { child.once('exit', done); child.once('error', done); });
}

const running = child => child && child.exitCode === null && child.signalCode === null;

// Closes the browser as quitting does (it saves), then ends whatever is left of its processes.
async function stop(side) {
  const child = side.child;
  if (!child) return;
  if (running(child)) {
    try {
      const [port, path] = (await readFile(join(side.data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
      const socket = new WebSocket(`ws://127.0.0.1:${Number(port)}${path.trim()}`);
      await new Promise((done, fail) => { socket.addEventListener('open', done, {once: true}); socket.addEventListener('error', fail, {once: true}); setTimeout(fail, 3000); });
      socket.send(JSON.stringify({id: 1, method: 'Browser.close'}));
      await Promise.race([side.exited, pause(20000)]);
      socket.close();
    } catch {}
  }
  if (running(child)) {
    await run('taskkill', ['/PID', String(child.pid), '/T', '/F']).catch(() => {});
    await Promise.race([side.exited, pause(10000)]);
  }
  side.child = undefined;
  await pause(3000);  // (its other processes let go of the folder)
}

// The first start of a data folder, on nothing: the browser marks it. Without the mark no QA switch is honoured.
async function mark(side) {
  await mkdir(side.data, {recursive: true});
  await start(side);
  await until(async () => { try { await access(join(side.data, 'Crescent Sync QA', 'mark')); return true; } catch { return false; } }, `the ${side.name} browser did not mark its data folder`, 60000);
  await stop(side);
  for (const file of Object.values(files)) if (file.startsWith(side.data)) await rm(file, {force: true});
}

// ---- what each side has ----

async function lines(file) {
  const text = await readFile(file, 'utf8').catch(() => '');
  return text.split('\n').slice(0, -1).filter(Boolean).map(line => { try { return JSON.parse(line); } catch { return {}; } });  // (the last line may be half written)
}
const hubState = async () => { try { return JSON.parse(await readFile(files.hubState, 'utf8')); } catch { return undefined; } };
const clientState = async () => (await lines(files.clientTrace)).filter(e => e.event === 'state').at(-1);
const nodesOf = async side => (side === sides.hub ? await hubState() : await clientState())?.nodes;
const byId = nodes => new Map(nodes.map(n => [n.id, n]));

async function until(look, why, ms = 120000) {
  const deadline = Date.now() + ms;
  for (;;) {
    for (const side of Object.values(sides)) if (side.child && !running(side.child)) throw Error(`the ${side.name} browser is gone (see ${at(side.name + '-output.txt')})`);
    const found = await look();
    if (found) return found;
    if (Date.now() > deadline) throw Error(why);
    await pause(500);
  }
}
const sees = (side, test, why, ms) => until(async () => { const nodes = await nodesOf(side); return nodes && test(byId(nodes), nodes) && nodes; }, why, ms);

// Asks a side to change its library (or, on the Hub, to do something): written when the last list was taken.
async function ask(side, edits) {
  const file = side === sides.hub ? files.hubEdits : files.clientEdits;
  await until(async () => { try { await access(file); return false; } catch { return true; } }, `the ${side.name} did not take the last changes`);
  await writeFile(file + '.tmp', JSON.stringify(edits));
  await rename(file + '.tmp', file);
}

// The same Spaces, folders, pins and Favorites on both, by id, with their names and addresses.
const library = nodes => nodes.filter(n => n.type !== 'profile').map(n => [n.id, n.type, n.parent, n.type === 'pin' ? n.url : n.name, n.type === 'pin' ? n.title : ''].join(' | ')).sort();
async function inStep(why) {
  let last;
  await until(async () => {
    const hub = await nodesOf(sides.hub), client = await nodesOf(sides.client);
    if (!hub || !client) return false;
    last = {hub: library(hub), client: library(client)};
    return JSON.stringify(last.hub) === JSON.stringify(last.client);
  }, why).catch(error => {
    const only = (a, b) => a.filter(row => !b.includes(row));
    throw Error(`${error.message}${last ? `\n    only on the Hub: ${JSON.stringify(only(last.hub, last.client))}\n    only on the joined computer: ${JSON.stringify(only(last.client, last.hub))}` : ''}`);
  });
}

async function check(name, body) {
  const started = Date.now();
  await body();
  console.log(`PASS ${name} (${Math.round((Date.now() - started) / 1000)} s)`);
}

let profile = '';
const id = () => `${profile}_${randomUUID()}`;
const space = (at, name) => ({op: 'create', type: 'space', id: at, parent: profile, name});
const pin = (at, parent, path, title) => ({op: 'create', type: 'pin', id: at, parent, url: 'https://example.com/' + path, title});

async function main() {
  const {hub, client} = sides;
  await mark(hub);
  await mark(client);
  await seed(hub);
  await seed(client);
  let hubSpace, clientPin, hubPin, renamedSpace;
  const second = {space: '', pins: []};

  await check('the Hub starts and turns sync on', async () => {
    await start(hub);
    await ask(hub, [{op: 'turn-on'}, {op: 'confirm-kit'}]);
    const nodes = await sees(hub, (_, all) => all.some(n => n.type === 'profile') && all.some(n => n.type === 'space'), 'the Hub never showed its Profile and Space');
    profile = nodes.find(n => n.type === 'profile').id;
    second.home = nodes.find(n => n.type === 'space').id;
    second.space = id();
    second.pins = [id(), id()];
    await ask(hub, [space(second.space, 'Reading on the Hub'), pin(second.pins[0], second.home, 'home', 'Hub home pin'), pin(second.pins[1], second.space, 'reading', 'Hub reading pin')]);
    await sees(hub, m => m.has(second.space) && second.pins.every(p => m.has(p)), 'the Hub did not take its own Space and pins');
  });

  await check('a second computer joins: the code, the question on the Hub, the answer', async () => {
    await ask(hub, [{op: 'pair'}]);
    const url = await until(async () => (await lines(files.secrets)).find(e => e.event === 'pairing-url')?.url, 'the Hub made no code');
    await writeFile(files.code, url);
    await start(client);
    await until(async () => (await lines(files.hubTrace)).some(e => e.event === 'link-asked'), 'the Hub was never asked');
    await until(async () => (await lines(files.clientTrace)).some(e => e.event === 'pull' && e.ok === true), 'the joined computer never pulled the Hub');
  });

  await check('the joined computer gets the Hub\'s Spaces and pins', async () => {
    await sees(client, m => m.has(second.space) && second.pins.every(p => m.has(p)) && m.has(second.home), 'the Hub\'s library did not arrive');
    await inStep('the two libraries differ after the join');
    const device = await until(async () => (await hubState())?.devices?.find(d => d.platform), 'the Hub never named the joined computer');
    if (device.platform !== 'windows' || /\bmac\b/i.test(device.name)) throw Error('the Hub knows the joined computer as ' + JSON.stringify(device));
    console.log(`     the Hub calls it "${device.name}" (${device.platform})`);
  });

  await check('a pin added on the joined computer arrives at the Hub', async () => {
    clientPin = id();
    await ask(client, [pin(clientPin, second.home, 'from-client', 'Added on the joined computer')]);
    await sees(client, m => m.has(clientPin), 'the joined computer did not add the pin');
    await sees(hub, m => m.get(clientPin)?.url === 'https://example.com/from-client', 'it did not arrive at the Hub');
  });
  await check('a pin added on the Hub arrives at the joined computer', async () => {
    hubPin = id();
    await ask(hub, [pin(hubPin, second.home, 'from-hub', 'Added on the Hub')]);
    await sees(client, m => m.get(hubPin)?.url === 'https://example.com/from-hub', 'it did not arrive');
    await inStep('the two libraries differ after the new pins');
  });

  await check('a rename on each side arrives on the other', async () => {
    await ask(client, [{op: 'rename', type: 'space', id: second.space, name: 'Reading (renamed on the joined computer)'}]);
    await sees(hub, m => m.get(second.space)?.name === 'Reading (renamed on the joined computer)', 'the Space\'s new name did not reach the Hub');
    await ask(hub, [{op: 'rename', type: 'pin', id: second.pins[0], title: 'Renamed on the Hub'}]);
    await sees(client, m => m.get(second.pins[0])?.title === 'Renamed on the Hub', 'the pin\'s new title did not reach the joined computer');
    await inStep('the two libraries differ after the renames');
  });

  await check('a removal on each side arrives on the other', async () => {
    await ask(client, [{op: 'remove', type: 'pin', id: hubPin}]);
    await sees(hub, m => m.has(clientPin) && !m.has(hubPin), 'the pin removed on the joined computer is still on the Hub');
    await ask(hub, [{op: 'remove', type: 'pin', id: clientPin}]);
    await sees(client, m => m.has(second.pins[0]) && !m.has(clientPin), 'the pin removed on the Hub is still on the joined computer');
    await inStep('the two libraries differ after the removals');
  });

  await check('a new Space on each side arrives on the other', async () => {
    renamedSpace = id();
    hubSpace = id();
    await ask(client, [space(renamedSpace, 'Made on the joined computer')]);
    await sees(hub, m => m.get(renamedSpace)?.name === 'Made on the joined computer', 'the joined computer\'s Space did not reach the Hub');
    await ask(hub, [space(hubSpace, 'Made on the Hub')]);
    await sees(client, m => m.get(hubSpace)?.name === 'Made on the Hub', 'the Hub\'s Space did not reach the joined computer');
    await inStep('the two libraries differ after the new Spaces');
  });

  await check('both browsers quit and started again are still in step', async () => {
    const before = library(await nodesOf(hub));
    await stop(client);
    await stop(hub);
    await rm(files.hubState, {force: true});
    const traced = (await lines(files.clientTrace)).length;
    await start(hub);
    await start(client);
    await until(async () => (await lines(files.clientTrace)).slice(traced).some(e => e.event === 'state'), 'the joined computer did not sync again');
    await inStep('the two libraries differ after the restart');
    const after = library(await nodesOf(hub));
    if (JSON.stringify(after) !== JSON.stringify(before)) throw Error(`the library changed across the restart:\n    before ${JSON.stringify(before)}\n    after  ${JSON.stringify(after)}`);
    const one = id(), other = id();
    await ask(client, [pin(one, second.home, 'after-restart-client', 'After the restart, joined')]);
    await ask(hub, [pin(other, second.home, 'after-restart-hub', 'After the restart, Hub')]);
    await sees(hub, m => m.has(one) && m.has(other), 'a pin made after the restart did not reach the Hub');
    await sees(client, m => m.has(one) && m.has(other), 'a pin made after the restart did not reach the joined computer');
  });

  await check('the Hub gone for a while and back', async () => {
    await stop(hub);
    const offline = id();
    // The joined computer tells what it has only after it has heard the Hub, so here it is the change itself that is waited for.
    const traced = (await lines(files.clientTrace)).length;
    await ask(client, [pin(offline, second.home, 'while-the-hub-was-gone', 'Made while the Hub was gone')]);
    await until(async () => (await lines(files.clientTrace)).slice(traced).some(e => e.event === 'qa-edits' && e.made === 1), 'the joined computer could not add a pin without the Hub');
    await pause(45000);
    await rm(files.hubState, {force: true});
    await start(hub);
    await sees(hub, m => m.has(offline), 'what was made without the Hub did not reach it', 240000);
    const back = id();
    await ask(hub, [pin(back, second.home, 'hub-is-back', 'The Hub is back')]);
    await sees(client, m => m.has(back), 'the joined computer does not hear the Hub again', 240000);
    await inStep('the two libraries differ after the Hub came back');
  });
}

let closing;
const close = () => closing ??= Promise.all([stop(sides.client), stop(sides.hub)]);
for (const signal of ['SIGINT', 'SIGTERM', 'SIGBREAK']) process.on(signal, () => close().finally(() => process.exit(130)));

console.log('Run folder: ' + dir);
try {
  await main();
  console.log('WINDOWS_SYNC_QA_PASS');
} catch (error) {
  process.exitCode = 1;
  console.log('FAIL ' + error.message);
  for (const [name, file] of [['Hub', files.hubTrace], ['joined computer', files.clientTrace]]) {
    console.log(`     last events of the ${name}: ` + (await lines(file)).filter(e => e.event !== 'state').slice(-12).map(e => JSON.stringify(e)).join('\n       '));
  }
} finally {
  await close();
}
