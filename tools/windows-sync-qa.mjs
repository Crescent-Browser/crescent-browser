// Copyright 2026 Crescent Authors. MIT License.
// Windows only. Real browsers on one computer keep one library in step: a Hub and computers that join it, over 127.0.0.1 (a test run listens nowhere else and asks no other Hub, so Windows Firewall has nothing to
// ask). No account and no account server: every host name resolves to nothing, and every browser gets a data folder and a config folder of its own under the scratch folder (never the person's). A build that is not
// official only: the switches this drives are compiled into no other (chromium/crescent/sync_qa_run.h, phone_sync_qa.h, mac_sync.h). Each data folder is first started empty, so that the browser marks it as a test
// run's (sync_qa_folder.h); the run's files are in "Crescent Sync QA" inside it, by names the browser chooses.
// What it checks:
//   1. the Hub turns sync on, a second computer asks with a code made for it, the question window is made on the Hub and its Allow button is pressed (--crescent-join-prompt-qa=allow);
//   2. the joined computer gets the Hub's two Profiles with their Spaces, folders, pins and Favorites, and the Hub knows it as a Windows computer;
//   3. pins, renames, removals, Spaces, folders, Favorites, a new order and a move between Spaces arrive on the other side, in both Profiles;
//   4. both browsers quit when asked and started again are still in step, and so after the Hub was gone for a while;
//   5. ended by force in the middle of work, neither side loses anything it had;
//   6. with its session files and its saved list of pins damaged, neither side loses a pin;
//   7. a deletion of most of a Profile's pins reaches the other computer with no question, both ways, and takes no other pin along;
//   8. a computer whose Profile has a library of its own is asked to merge or keep it, and each answer does what it says.
// CRESCENT_QA_HEADLESS=1: no window is shown, for a run beside a person at the computer.
// Usage: node tools/windows-sync-qa.mjs <chrome.exe> <scratch folder>
// With CRESCENT_SYNC_QA_OTHER=<address>:<port> and CRESCENT_SYNC_QA_OTHER_SECRET=<file>, the joined computer is another one: a Mac that runs tools/sync-qa-other-computer.mjs. What needs its files (point 6) is left out.
// When that Mac's script was started as the Hub, the Mac is the Hub and this PC's browsers join it (the Mac answers its question without the window's button).
// The run's folder is left in the scratch folder, with each side's traces and the browsers' output.
import {execFile, spawn} from 'node:child_process';
import {randomUUID} from 'node:crypto';
import {appendFileSync, createWriteStream} from 'node:fs';
import {access, mkdir, mkdtemp, readdir, readFile, rename, rm, writeFile} from 'node:fs/promises';
import {connect, createServer} from 'node:net';
import {hostname} from 'node:os';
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
const run = promisify(execFile);

// More than 25 pages and more than a quarter of the Profile: what older versions asked about.
const kMany = 40, kRemoved = 30;
// mac_sync.h: View::Phase::kChoose, as the joined computer's trace numbers it.
const kChoosePhase = 3;

const inside = (name, file) => at(name + '-data', 'Crescent Sync QA', file);
const hub = {
  name: 'hub', data: at('hub-data'), spaces: ['Home'],
  switches: ['--crescent-phone-sync-qa', '--crescent-phone-sync-qa-secrets', '--crescent-phone-sync-qa-edits', '--crescent-phone-sync-qa-state', '--crescent-join-prompt-qa=allow'],
  trace: inside('hub', 'hub-trace.jsonl'), edits: inside('hub', 'hub-edits.json'), secrets: inside('hub', 'hub-secrets.jsonl'), state: inside('hub', 'hub-state.json'),
};
const joiner = (name, spaces) => ({
  name, data: at(name + '-data'), spaces,
  switches: ['--crescent-join-hub-qa', '--crescent-join-hub-qa-pair', '--crescent-mac-sync-qa', '--crescent-mac-sync-qa-edits'],
  trace: inside(name, 'client-trace.jsonl'), edits: inside(name, 'client-edits.json'), code: inside(name, 'join-code.txt'),
});
const client = joiner('client', ['Home']);
const merging = joiner('merging', ['Own work', 'Own reading']);
const keeping = joiner('keeping', ['Own work', 'Own reading']);
const sides = [hub, client, merging, keeping];

// ---- the other machine: the joined computer, or the Hub ----
// Its trace (a Hub's codes and state too) is copied here as it grows, its code and changes go there, and connections made from here carry what its browser says to the Hub on this computer's 127.0.0.1, or what this
// computer's browsers say to its Hub.
async function reachOther(where, secretFile) {
  const secret = (await readFile(secretFile, 'utf8')).trim(), [host, port] = where.split(':');
  const dial = hello => new Promise((done, fail) => {
    const socket = connect({host, port: Number(port)}, () => { socket.setNoDelay(true); socket.write(JSON.stringify({secret, ...hello}) + '\n'); done(socket); });
    socket.once('error', fail);
    socket.on('error', () => {});
  });
  const line = await dial({kind: 'ask'});
  const answers = new Map();
  let text = '', next = 0, from = 0, over = false;
  line.setEncoding('utf8');
  line.on('data', chunk => {
    text += chunk;
    for (let end; (end = text.indexOf('\n')) >= 0; text = text.slice(end + 1)) { const answer = JSON.parse(text.slice(0, end)); answers.get(answer.id)?.(answer); answers.delete(answer.id); }
  });
  line.on('close', () => { over = true; for (const answer of answers.values()) answer({error: 'the other computer is gone'}); });
  const say = async (op, more = {}) => {
    if (over) throw Error('the other computer is gone');
    const answer = await new Promise(done => { answers.set(++next, done); line.write(JSON.stringify({id: next, op, ...more}) + '\n'); });
    if (answer.error) throw Error(`the other computer, asked to ${op}: ${answer.error}`);
    return answer;
  };
  const about = await say('hello'), side = about.role === 'hub' ? hub : client;
  let secrets = '', state = '';
  await mkdir(join(side.data, 'Crescent Sync QA'), {recursive: true});
  const looking = async () => {
    while (!over) {
      try {
        const seen = await say('look', {from});
        const bytes = Buffer.from(seen.text, 'base64');
        if (bytes.length) { appendFileSync(side.trace, bytes); from += bytes.length; }
        if (side.child && !seen.running && side.child.started) side.child.exitCode = 0;
        if (seen.secrets && seen.secrets !== secrets) await writeFile(side.secrets, secrets = seen.secrets);
        if (side.child && seen.state && seen.state !== state) { await writeFile(side.state + '.tmp', state = seen.state); await rename(side.state + '.tmp', side.state); }
        // The local file of changes stands for the one over there: gone when the browser there took it.
        const edits = await readFile(side.edits, 'utf8').catch(() => '');
        if (edits && !side.sent && (await say('edits', {text: edits})).taken) side.sent = true;
        else if (edits && side.sent && !seen.pending && !(await say('look', {from})).pending) { await rm(side.edits, {force: true}); side.sent = false; }
      } catch (error) { if (!over) console.log('     ' + error.message); }
      await pause(400);
    }
  };
  looking();
  const lead = async hubPort => {
    const far = await dial({kind: 'tunnel', port: hubPort});
    far.once('data', first => {
      lead(hubPort).catch(() => {});  // (another one is ready at once)
      const near = connect({host: '127.0.0.1', port: hubPort});
      for (const [a, b] of [[near, far], [far, near]]) { a.on('error', () => b.destroy()); a.on('close', () => b.destroy()); }
      if (first.length > 3) near.write(first.subarray(3));
      near.pipe(far);
      far.pipe(near);
    });
  };
  let tunnel = 0;
  const doors = new Map();  // by the port a code named
  side.other = {
    ...about,
    async code(url) {
      await say('code', {text: url});
      const {routes} = JSON.parse(Buffer.from(new URL(url).searchParams.get('d'), 'base64url'));
      const hubPort = routes.find(r => r.host === '127.0.0.1')?.port;
      if (!hubPort) throw Error('the code names no Hub on this computer');
      if (!tunnel) for (tunnel = 0; tunnel < 12; ++tunnel) await lead(hubPort);
    },
    // The Hub is over there: whoever connects to the port its code names on this computer's 127.0.0.1 is led to it, at whatever port it has since a restart.
    async open(url) {
      const {routes} = JSON.parse(Buffer.from(new URL(url).searchParams.get('d'), 'base64url'));
      const hubPort = routes.find(r => r.host === '127.0.0.1')?.port;
      if (!hubPort) throw Error('the code names no Hub on 127.0.0.1');
      if (doors.has(hubPort)) return;
      const door = createServer({pauseOnConnect: true}, near => {
        near.on('error', () => {});
        dial({kind: 'hub'}).then(far => { for (const [a, b] of [[near, far], [far, near]]) { a.on('error', () => b.destroy()); a.on('close', () => b.destroy()); a.pipe(b); } near.resume(); }, () => near.destroy());
      });
      await new Promise((done, fail) => { door.once('error', fail); door.listen(hubPort, '127.0.0.1', done); });
      doors.set(hubPort, door);
    },
    async start() { state = ''; await say('start'); side.child = {exitCode: null, signalCode: null, started: true}; },
    async end(how) { side.child = undefined; await say(how); },
    async leave() { for (const door of doors.values()) door.close(); if (!over) { await say('quit').catch(() => {}); over = true; line.destroy(); } },
  };
  return side;
}

async function seed(side) {
  if (side.other) return;
  await mkdir(join(side.data, 'Default'), {recursive: true});
  // Setup is done (no Welcome window in front), and the Profile has these Spaces.
  await writeFile(join(side.data, 'Default', 'Preferences'),
    JSON.stringify({crescent: {onboarding: {completed: true}, workspace_registry: {version: 1, spaces: side.spaces.map(name => ({id: randomUUID(), name}))}}}));
}

async function start(side) {
  await rm(join(side.data, 'DevToolsActivePort'), {force: true});
  if (side.state) await rm(side.state, {force: true});
  side.since = (await lines(side.trace)).length;  // (what the last run traced is not what this one has)
  if (side.other) return side.other.start();
  const log = createWriteStream(at(side.name + '-output.txt'), {flags: 'a'});
  const child = spawn(binary, [
    ...(process.env.CRESCENT_QA_HEADLESS ? ['--headless=new', '--disable-gpu'] : []), '--user-data-dir=' + side.data, '--use-mock-keychain', '--no-first-run', '--no-default-browser-check', '--disable-background-networking', '--disable-component-update',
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

// Ends all of the browser's processes at once: nothing is saved on the way out.
async function kill(side) {
  if (side.other) return side.other.end('kill');
  const child = side.child;
  if (!child) return;
  if (running(child)) {
    await run('taskkill', ['/PID', String(child.pid), '/T', '/F']).catch(() => {});
    await Promise.race([side.exited, pause(10000)]);
  }
  side.child = undefined;
  await pause(3000);  // (its other processes let go of the folder)
}

// Closes the browser as quitting does (it saves), then ends whatever is left of it. False: it did not quit when asked.
async function stop(side) {
  if (side.other) return side.other.end('stop').then(() => true);
  const child = side.child;
  if (!child) return true;
  let quit = false;
  if (running(child)) {
    try {
      const [port, path] = (await readFile(join(side.data, 'DevToolsActivePort'), 'utf8')).trim().split('\n');
      const socket = new WebSocket(`ws://127.0.0.1:${Number(port)}${path.trim()}`);
      await new Promise((done, fail) => { socket.addEventListener('open', done, {once: true}); socket.addEventListener('error', fail, {once: true}); setTimeout(fail, 3000); });
      socket.send(JSON.stringify({id: 1, method: 'Browser.close'}));
      await Promise.race([side.exited, pause(90000)]);  // (at times Windows takes up to 27 s to free the memory of a browser that has ended)
      socket.close();
    } catch {}
    quit = !running(child);
  }
  await kill(side);
  return quit;
}
async function quit(side) {
  if (!await stop(side)) throw Error(`the ${side.name} browser did not quit when asked: it had to be ended by force (see ${at(side.name + '-output.txt')})`);
}

// The first start of a data folder, on nothing: the browser marks it. Without the mark no QA switch is honoured.
async function mark(side) {
  if (side.other) return;
  await mkdir(side.data, {recursive: true});
  await start(side);
  await until(async () => { try { await access(join(side.data, 'Crescent Sync QA', 'mark')); return true; } catch { return false; } }, `the ${side.name} browser did not mark its data folder`, 60000);
  await stop(side);
  for (const file of [side.trace, side.edits, side.secrets, side.state, side.code]) if (file) await rm(file, {force: true});
}

// ---- what each side has ----

async function lines(file) {
  const text = await readFile(file, 'utf8').catch(() => '');
  return text.split('\n').slice(0, -1).filter(Boolean).map(line => { try { return JSON.parse(line); } catch { return {}; } });  // (the last line may be half written)
}
const traced = async side => (await lines(side.trace)).slice(side.since);
const hubState = async () => { try { return JSON.parse(await readFile(hub.state, 'utf8')); } catch { return undefined; } };
const nodesOf = async side => (side === hub ? await hubState() : (await traced(side)).filter(e => e.event === 'state').at(-1))?.nodes;
const byId = nodes => new Map(nodes.map(n => [n.id, n]));

async function until(look, why, ms = 120000) {
  const deadline = Date.now() + ms;
  for (;;) {
    for (const side of sides) if (side.child && !running(side.child)) throw Error(`the ${side.name} browser is gone (see ${at(side.name + '-output.txt')})`);
    const found = await look();
    if (found) return found;
    if (Date.now() > deadline) throw Error(why);
    await pause(500);
  }
}
const sees = (side, test, why, ms) => until(async () => { const nodes = await nodesOf(side); return nodes && test(byId(nodes), nodes) && nodes; }, why, ms);
// The members of a list, in the order the browser has them.
const under = (nodes, parent, type) => nodes.filter(n => n.parent === parent && (!type || n.type === type)).map(n => n.id);
const ordered = (side, parent, want, why) => sees(side, (_, all) => JSON.stringify(under(all, parent).filter(i => want.includes(i))) === JSON.stringify(want), why);

// Asks a side to change its library or to answer something: written when the last list was taken.
async function ask(side, edits) {
  await until(async () => { try { await access(side.edits); return false; } catch { return true; } }, `the ${side.name} did not take the last changes`);
  await writeFile(side.edits + '.tmp', JSON.stringify(edits));
  await rename(side.edits + '.tmp', side.edits);
}
const taken = side => until(async () => { try { await access(side.edits); return false; } catch { return true; } }, `the ${side.name} did not take the last changes`);

// The same Spaces, folders, pins and Favorites on both, by id, with their names and addresses.
const library = nodes => nodes.filter(n => n.type !== 'profile').map(n => [n.id, n.type, n.parent, n.type === 'pin' ? n.url : n.name, n.type === 'pin' ? n.title : ''].join(' | ')).sort();
const only = (a, b) => a.filter(row => !b.includes(row));
async function inStep(why, other = client) {
  let last;
  await until(async () => {
    const here = await nodesOf(hub), there = await nodesOf(other);
    if (!here || !there) return false;
    last = {hub: library(here), other: library(there)};
    return JSON.stringify(last.hub) === JSON.stringify(last.other);
  }, why).catch(error => {
    throw Error(`${error.message}${last ? `\n    only on the Hub: ${JSON.stringify(only(last.hub, last.other))}\n    only on the ${other.name} computer: ${JSON.stringify(only(last.other, last.hub))}` : ''}`);
  });
}

// CRESCENT_SYNC_QA_ONLY=<words of some steps' names, "|" between them>: after the first steps, which make the two browsers, only those run.
const wanted = process.env.CRESCENT_SYNC_QA_ONLY ? new RegExp(process.env.CRESCENT_SYNC_QA_ONLY) : null;
let steps = 0;
async function check(name, body) {
  if (++steps > 3 && wanted && !wanted.test(name)) return;
  const started = Date.now();
  await body();
  console.log(`PASS ${name} (${Math.round((Date.now() - started) / 1000)} s)`);
}

let profile = '';
const id = () => `${profile}_${randomUUID()}`;
// (Every change names its Profile: the joined computer has two, in no order the test should lean on.)
const space = (at, name) => ({op: 'create', type: 'space', id: at, parent: profile, profile, name});
const folder = (at, parent, name) => ({op: 'create', type: 'folder', id: at, parent, profile, name});
const pin = (at, parent, path, title) => ({op: 'create', type: 'pin', id: at, parent, profile, url: 'https://example.com/' + path, title});
const remove = (type, at) => ({op: 'remove', type, id: at, profile});
const move = (type, at, parent) => ({op: 'move', type, id: at, parent, profile});
const retitle = (type, at, to) => ({op: 'rename', type, id: at, profile, ...(type === 'pin' ? {title: to} : {name: to})});

// The Hub makes a code, `side` asks with it, and the Hub's question window is made and its Allow button pressed.
async function pairWith(side) {
  const secrets = (await lines(hub.secrets)).length, events = (await lines(hub.trace)).length;
  await ask(hub, [{op: 'pair'}]);
  const url = await until(async () => (await lines(hub.secrets)).slice(secrets).find(e => e.event === 'pairing-url')?.url, 'the Hub made no code');
  if (hub.other) await hub.other.open(url);
  if (side.other) await side.other.code(url);
  else await writeFile(side.code, url);
  await start(side);
  const since = async () => (await lines(hub.trace)).slice(events);
  await until(async () => (await since()).some(e => e.event === 'link-asked'), 'the Hub was never asked');
  if (hub.other) return;  // (a Mac answers without the window)
  const pressed = await until(async () => (await since()).find(e => e.event === 'join-prompt'), 'the question window\'s button was never pressed');
  if (pressed.made !== 1) throw Error('the Hub had no question window to press a button of');
}

async function main() {
  if (process.env.CRESCENT_SYNC_QA_OTHER) {
    const side = await reachOther(process.env.CRESCENT_SYNC_QA_OTHER, process.env.CRESCENT_SYNC_QA_OTHER_SECRET);
    console.log(`The ${side === hub ? 'Hub' : 'joined computer'} is "${side.other.name}" (${side.other.platform})`);
  }
  await mark(hub);
  await mark(client);
  await seed(hub);
  await seed(client);
  let home, secondProfile, secondHome, reading, secondPin;
  const pins = [];

  await check('the Hub starts, turns sync on and has two Profiles', async () => {
    await start(hub);
    await ask(hub, [{op: 'turn-on'}, {op: 'confirm-kit'}]);
    const nodes = await sees(hub, (_, all) => all.some(n => n.type === 'profile') && all.some(n => n.type === 'space'), 'the Hub never showed its Profile and Space');
    home = nodes.find(n => n.type === 'space').id;
    profile = nodes.find(n => n.type === 'space').parent;
    reading = id();
    pins.push(id(), id());
    await ask(hub, [space(reading, 'Reading on the Hub'), pin(pins[0], home, 'home', 'Hub home pin'), pin(pins[1], reading, 'reading', 'Hub reading pin')]);
    await sees(hub, m => m.has(reading) && pins.every(p => m.has(p)), 'the Hub did not take its own Space and pins');
    await ask(hub, [{op: 'new-profile'}]);
    const two = await sees(hub, (_, all) => all.filter(n => n.type === 'profile').length === 2 && all.some(n => n.type === 'space' && n.parent !== profile), 'the Hub never had a second Profile with a Space');
    secondProfile = two.find(n => n.type === 'profile' && n.id !== profile).id;
    secondHome = two.find(n => n.type === 'space' && n.parent === secondProfile).id;
    secondPin = id();
    await ask(hub, [{...pin(secondPin, secondHome, 'second-profile', 'In the second Profile'), profile: secondProfile}]);
    await sees(hub, m => m.has(secondPin), 'the Hub did not pin in its second Profile');
  });

  await check('a second computer joins: the code, the question window on the Hub, its button', async () => {
    await pairWith(client);
    await until(async () => (await traced(client)).some(e => e.event === 'pull' && e.ok === true), 'the joined computer never pulled the Hub');
  });

  await check('the joined computer gets both Profiles of the Hub', async () => {
    await sees(client, m => m.has(reading) && m.has(home) && m.has(secondPin) && pins.every(p => m.has(p)), 'the Hub\'s library did not arrive', 240000);
    await inStep('the two libraries differ after the join');
    const device = await until(async () => (await hubState())?.devices?.find(d => d.platform), 'the Hub never named the joined computer');
    // With no name typed in Settings the computer is called what its system calls it.
    const own = client.other?.name ?? hostname();
    // (A Mac's network name is its name without spaces and signs: "Ann's Mac" is Anns-Mac.)
    const bare = name => name.toLowerCase().replace(/[^\p{L}\p{N}]/gu, ''), same = name => client.other ? bare(name) === bare(own) : name === own;
    if (device.platform !== (client.other ? 'macos' : 'windows') || (!client.other && /\bmac\b/i.test(device.name)) || (Buffer.byteLength(own) <= 64 && !same(device.name))) throw Error('the Hub knows the joined computer as ' + JSON.stringify(device));
    console.log(`     the Hub calls it "${device.name}" (${device.platform})`);
  });

  let clientPin, hubPin;
  await check('a pin added on either side arrives on the other', async () => {
    clientPin = id();
    await ask(client, [pin(clientPin, home, 'from-client', 'Added on the joined computer')]);
    await sees(client, m => m.has(clientPin), 'the joined computer did not add the pin');
    await sees(hub, m => m.get(clientPin)?.url === 'https://example.com/from-client', 'it did not arrive at the Hub');
    hubPin = id();
    await ask(hub, [pin(hubPin, home, 'from-hub', 'Added on the Hub')]);
    await sees(client, m => m.get(hubPin)?.url === 'https://example.com/from-hub', 'it did not arrive');
    await inStep('the two libraries differ after the new pins');
  });

  await check('a rename on each side arrives on the other', async () => {
    await ask(client, [retitle('space', reading, 'Reading (renamed on the joined computer)')]);
    await sees(hub, m => m.get(reading)?.name === 'Reading (renamed on the joined computer)', 'the Space\'s new name did not reach the Hub');
    await ask(hub, [retitle('pin', pins[0], 'Renamed on the Hub')]);
    await sees(client, m => m.get(pins[0])?.title === 'Renamed on the Hub', 'the pin\'s new title did not reach the joined computer');
    await inStep('the two libraries differ after the renames');
  });

  await check('a removal on each side arrives on the other', async () => {
    await ask(client, [remove('pin', hubPin)]);
    await sees(hub, m => m.has(clientPin) && !m.has(hubPin), 'the pin removed on the joined computer is still on the Hub');
    await ask(hub, [remove('pin', clientPin)]);
    await sees(client, m => m.has(pins[0]) && !m.has(clientPin), 'the pin removed on the Hub is still on the joined computer');
    await inStep('the two libraries differ after the removals');
  });

  let made;
  await check('a new Space on each side arrives on the other', async () => {
    made = id();
    const hubSpace = id();
    await ask(client, [space(made, 'Made on the joined computer')]);
    await sees(hub, m => m.get(made)?.name === 'Made on the joined computer', 'the joined computer\'s Space did not reach the Hub');
    await ask(hub, [space(hubSpace, 'Made on the Hub')]);
    await sees(client, m => m.get(hubSpace)?.name === 'Made on the Hub', 'the Hub\'s Space did not reach the joined computer');
    await inStep('the two libraries differ after the new Spaces');
  });

  await check('folders arrive with what is in them, are renamed and removed', async () => {
    const box = id(), inBox = id(), second = id(), inSecond = id();
    await ask(client, [folder(box, home, 'Folder from the joined computer'), pin(inBox, box, 'in-folder', 'In the folder')]);
    await sees(hub, m => m.get(box)?.parent === home && m.get(inBox)?.parent === box, 'the joined computer\'s folder did not reach the Hub');
    await ask(hub, [move('pin', pins[0], box), folder(second, reading, 'Folder from the Hub'), pin(inSecond, second, 'in-hub-folder', 'In the Hub\'s folder')]);
    await sees(client, m => m.get(pins[0])?.parent === box && m.get(inSecond)?.parent === second, 'what the Hub put into folders did not arrive');
    await ask(hub, [retitle('folder', box, 'Folder renamed on the Hub')]);
    await sees(client, m => m.get(box)?.name === 'Folder renamed on the Hub', 'the folder\'s new name did not arrive');
    await ask(client, [remove('folder', second)]);
    await sees(hub, m => m.has(box) && !m.has(second) && !m.has(inSecond), 'the folder removed on the joined computer is still on the Hub');
    await inStep('the two libraries differ after the folders');
  });

  await check('Favorites arrive on the other side and go from it', async () => {
    const mine = id(), theirs = id(), fav = 'fav:' + profile;
    await ask(client, [pin(mine, fav, 'favorite-client', 'Favorite of the joined computer')]);
    await sees(hub, m => m.get(mine)?.parent === fav, 'the joined computer\'s Favorite did not reach the Hub');
    await ask(hub, [pin(theirs, fav, 'favorite-hub', 'Favorite of the Hub')]);
    await sees(client, m => m.get(theirs)?.parent === fav, 'the Hub\'s Favorite did not arrive');
    await ask(hub, [remove('pin', mine)]);
    await sees(client, m => m.has(theirs) && !m.has(mine), 'the Favorite removed on the Hub is still on the joined computer');
    await inStep('the two libraries differ after the Favorites');
  });

  const row = [];
  await check('a new order of pins and of Spaces arrives on the other side', async () => {
    const list = id();
    row.push(id(), id(), id());
    await ask(hub, [space(list, 'In order'), ...row.map((p, i) => pin(p, list, 'order-' + i, 'Order ' + i))]);
    await sees(client, m => row.every(p => m.has(p)), 'the pins to be put in order did not arrive');
    const reversed = [...row].reverse();
    await ask(client, [{op: 'order', type: 'space', parent: list, profile, order: reversed}]);
    await ordered(client, list, reversed, 'the joined computer did not reorder its own pins');
    await ordered(hub, list, reversed, 'the new order of pins did not reach the Hub');
    const spaces = under(await nodesOf(hub), profile, 'space');
    const moved = [spaces[0], list, ...spaces.slice(1).filter(s => s !== list)];
    await ask(hub, [{op: 'order', type: 'profile', parent: profile, profile, order: moved}]);
    await ordered(hub, profile, moved, 'the Hub did not reorder its own Spaces');
    await ordered(client, profile, moved, 'the new order of Spaces did not arrive');
    await inStep('the two libraries differ after the new orders');
  });

  await check('a pin moved to another Space moves on the other side', async () => {
    await ask(client, [move('pin', row[0], home)]);
    await sees(hub, m => m.get(row[0])?.parent === home, 'the pin moved on the joined computer did not move on the Hub');
    await ask(hub, [move('pin', row[1], reading)]);
    await sees(client, m => m.get(row[1])?.parent === reading, 'the pin moved on the Hub did not move on the joined computer');
    await inStep('the two libraries differ after the moves');
  });

  await check('the second Profile keeps in step both ways', async () => {
    const mine = id(), theirs = id();
    await ask(client, [{...pin(mine, secondHome, 'second-client', 'Second Profile, joined'), profile: secondProfile}]);
    await sees(hub, m => m.get(mine)?.parent === secondHome, 'the joined computer\'s pin in the second Profile did not reach the Hub');
    await ask(hub, [{...pin(theirs, secondHome, 'second-hub', 'Second Profile, Hub'), profile: secondProfile}, {...remove('pin', secondPin), profile: secondProfile}]);
    await sees(client, m => m.has(theirs) && !m.has(secondPin), 'the Hub\'s changes in the second Profile did not arrive');
    await inStep('the two libraries differ in the second Profile');
  });

  // A Space moved to another Profile is made anew there and deleted in the first (docs/plans/all-profiles-sync.md, section 13): one whole Space, in the other Profile, on both computers, and none of its old ids
  // anywhere. Deleted, it goes from both.
  async function movedToTheOtherProfile(from, name) {
    const other = from === hub ? client : hub;
    const going = id(), inside = id(), loose = id(), within = id(), old = [going, inside, loose, within];
    await ask(from, [space(going, name), folder(inside, going, name + ' folder'), pin(loose, going, name + '-loose', name + ' loose'), pin(within, inside, name + '-within', name + ' within')]);
    for (const side of [hub, client]) await sees(side, m => old.every(i => m.has(i)), `the Space to move did not reach the ${side.name} browser`);
    await inStep('the two libraries differ with the Space to move');
    await ask(from, [{op: 'move-space', id: going, profile, to: secondProfile}]);
    const whole = (m, all) => {
      const one = field => value => { const found = all.filter(n => (n[field] ?? '') === value); return found.length === 1 ? found[0] : null; };
      const moved = one('name')(name), kept = one('name')(name + ' folder'), top = one('title')(name + ' loose'), deep = one('title')(name + ' within');
      return Boolean(moved && kept && top && deep) && moved.parent === secondProfile && kept.parent === moved.id && top.parent === moved.id && deep.parent === kept.id && old.every(i => !m.has(i));
    };
    const as = async (side, what, wait) => sees(side, whole, what, wait).catch(async error => {
      const there = (await nodesOf(side)).filter(n => (n.name ?? '').startsWith(name) || (n.title ?? '').startsWith(name));
      throw Error(`${error.message}\n    first Profile ${profile}, second ${secondProfile}, the Space before ${going}\n    ${there.map(n => JSON.stringify([n.type, n.id, n.parent, n.name || n.title])).join('\n    ')}`);
    });
    for (const side of [from, other]) await as(side, `the Space is not in the other Profile once on the ${side.name} browser`, 90000);
    await pause(45000);  // (a round that brings one back comes a little later)
    for (const side of [from, other]) await as(side, `the Space is not in the other Profile once on the ${side.name} browser, a while later`, 5000);
    const now = (await nodesOf(from)).find(n => n.type === 'space' && n.name === name).id;
    await ask(from, [{...remove('space', now), profile: secondProfile}]);
    for (const side of [from, other]) await sees(side, (m, all) => !all.some(n => n.name === name || (n.title ?? '').startsWith(name)), `the Space deleted after its move is still on the ${side.name} browser`);
    await inStep('the two libraries differ after the moved Space was deleted');
  }
  await check('a Space moved to the other Profile on the Hub is there once', () => movedToTheOtherProfile(hub, 'Moved on the Hub'));
  await check('a Space moved to the other Profile on the joined computer is there once', () => movedToTheOtherProfile(client, 'Moved on the joined computer'));

  await check('both browsers quit and started again are still in step', async () => {
    const before = library(await nodesOf(hub));
    await quit(client);
    await quit(hub);
    await start(hub);
    await start(client);
    await inStep('the two libraries differ after the restart');
    const after = library(await nodesOf(hub));
    if (JSON.stringify(after) !== JSON.stringify(before)) throw Error(`the library changed across the restart:\n    gone ${JSON.stringify(only(before, after))}\n    new  ${JSON.stringify(only(after, before))}`);
    const one = id(), other = id();
    await ask(client, [pin(one, home, 'after-restart-client', 'After the restart, joined')]);
    await ask(hub, [pin(other, home, 'after-restart-hub', 'After the restart, Hub')]);
    await sees(hub, m => m.has(one) && m.has(other), 'a pin made after the restart did not reach the Hub');
    await sees(client, m => m.has(one) && m.has(other), 'a pin made after the restart did not reach the joined computer');
    await inStep('the two libraries differ after the pins made after the restart');
  });

  await check('the Hub gone for a while and back', async () => {
    await quit(hub);
    const offline = id();
    // The joined computer tells what it has only after it has heard the Hub, so here it is the change itself that is waited for.
    const from = (await lines(client.trace)).length;
    await ask(client, [pin(offline, home, 'while-the-hub-was-gone', 'Made while the Hub was gone')]);
    await until(async () => (await lines(client.trace)).slice(from).some(e => e.event === 'qa-edits' && e.made === 1), 'the joined computer could not add a pin without the Hub');
    await pause(45000);
    await start(hub);
    await sees(hub, m => m.has(offline), 'what was made without the Hub did not reach it', 240000);
    const back = id();
    await ask(hub, [pin(back, home, 'hub-is-back', 'The Hub is back')]);
    await sees(client, m => m.has(back), 'the joined computer does not hear the Hub again', 240000);
    await inStep('the two libraries differ after the Hub came back');
  });

  // What both had before stays on both: whether the last changes, made as the browser was ended, survived is its own matter, but they are the same on both sides.
  async function endedByForce(side) {
    const other = side === hub ? client : hub;
    const arrived = id();
    await ask(side, [pin(arrived, home, 'before-kill-' + side.name, 'Made before the ' + side.name + ' was ended')]);
    await sees(other, m => m.has(arrived), 'a pin made before the browser was ended did not arrive');
    await inStep('the two libraries differ before the browser is ended');
    const had = library(await nodesOf(hub));
    await ask(side, [0, 1, 2].map(i => pin(id(), home, `during-kill-${side.name}-${i}`, 'Made as the browser was ended')));
    await taken(side);
    await kill(side);
    await start(side);
    await inStep(`the two libraries differ after the ${side.name} browser was ended by force`);
    await pause(30000);  // (a loss that only a later look would send is still a loss)
    await inStep(`the two libraries differ a while after the ${side.name} browser was ended by force`);
    const lost = only(had, library(await nodesOf(hub)));
    if (lost.length) throw Error(`ending the ${side.name} browser by force lost: ${JSON.stringify(lost)}`);
  }
  await check('the joined computer ended by force in the middle of work loses nothing', () => endedByForce(client));
  await check('the Hub ended by force in the middle of work loses nothing', () => endedByForce(hub));

  // The files a browser starts from are damaged while it is closed: its open windows (Sessions), and `spoil` changes the saved list of pins of each Profile. Nothing says the person removed
  // a pin, so none may go, here or on the other side.
  async function damaged(side, what, spoil) {
    await inStep('the two libraries differ before the files are damaged');
    const had = library(await nodesOf(hub));
    await quit(side);
    let spoiled = 0;
    for (const entry of await readdir(side.data, {withFileTypes: true})) {
      const file = join(side.data, entry.name, 'Preferences');
      const text = entry.isDirectory() && await readFile(file, 'utf8').catch(() => '');
      if (!text) continue;
      const prefs = JSON.parse(text), kept = prefs.crescent?.kept_pins;
      for (const folder of ['Sessions', 'Sessions_Encrypted']) {
        for (const session of await readdir(join(side.data, entry.name, folder), {withFileTypes: true, recursive: true}).catch(() => [])) {
          if (session.isFile()) await writeFile(join(session.parentPath, session.name), 'damaged');
        }
      }
      if (!kept?.length) continue;
      spoiled += kept.length;
      spoil(prefs.crescent);
      await writeFile(file, JSON.stringify(prefs));
    }
    if (spoiled < 5) throw Error(`the ${side.name} browser had saved only ${spoiled} pins`);
    await start(side);
    await inStep(`the two libraries differ after ${what} of the ${side.name} browser`);
    await pause(30000);  // (a loss that only a later look would send is still a loss)
    await inStep(`the two libraries differ a while after ${what} of the ${side.name} browser`);
    const now = library(await nodesOf(hub)), lost = only(had, now), more = only(now, had);
    if (lost.length || more.length) throw Error(`damaging ${what} of the ${side.name} browser lost ${JSON.stringify(lost)} and made ${JSON.stringify(more)}`);
  }
  for (const side of [client, hub].filter(one => !one.other)) {
    const name = side === hub ? 'the Hub' : 'the joined computer';
    await check(`${name} without its session files loses no pin`, () => damaged(side, 'the session files', () => {}));
    await check(`${name} with a damaged list of pins loses none`, () => damaged(side, 'a part of the saved list', crescent => { for (let i = 0; i < crescent.kept_pins.length; i += 3) delete crescent.kept_pins[i].url; }));
    await check(`${name} without its list of pins loses none`, () => damaged(side, 'the whole saved list', crescent => { delete crescent.kept_pins; }));
  }

  // Fills a Space of the Hub with many pins and waits until both have them.
  async function bulk(name) {
    const list = id(), many = Array.from({length: kMany}, id);
    await ask(hub, [space(list, name), ...many.map((p, i) => pin(p, list, `${name}-${i}`, `${name} ${i}`))]);
    await sees(client, m => many.every(p => m.has(p)), 'the many pins did not arrive', 240000);
    await inStep('the two libraries differ with the many pins');
    return many;
  }
  // What a person deletes goes from every computer without a question, however much it is (docs/plans/removals-without-questions.md).
  async function deletedAtOnce(from, to, name) {
    const many = await bulk(name), removed = many.slice(0, kRemoved), kept = many.slice(kRemoved);
    const line = (await lines(client.trace)).length;
    await ask(from, removed.map(p => remove('pin', p)));
    await sees(to, m => removed.every(p => !m.has(p)) && kept.every(p => m.has(p)), `the many deleted pins did not go from the ${to.name} computer, or took others along`, 120000);
    await inStep('the two libraries differ after the many deletions');
    await pause(15000);  // (nothing comes back, and nothing else goes)
    await inStep('the two libraries differ a while after the many deletions');
    const now = byId(await nodesOf(hub));
    if (removed.some(p => now.has(p)) || kept.some(p => !now.has(p))) throw Error('a deleted pin came back, or another one went');
    if ((await hubState())?.held?.length || (await lines(client.trace)).slice(line).some(e => e.held > 0)) throw Error('a question was asked about what the person deleted');
  }
  await check('many pins deleted on the joined computer go from the Hub too, with no question', () => deletedAtOnce(client, hub, 'Bulk one'));
  await check('many pins deleted on the Hub go from the joined computer too, with no question', () => deletedAtOnce(hub, client, 'Bulk two'));

  await quit(client);

  // A computer whose Default Profile has two Spaces and two pins of its own joins, is asked, and is given `choice`.
  async function joinWithItsOwn(side, choice) {
    await mark(side);
    await seed(side);
    await pairWith(side);
    await until(async () => (await traced(side)).some(e => e.phase === kChoosePhase), `the ${side.name} computer was not asked whether to merge or keep its library`, 240000);
    const own = [0, 1].map(i => `https://example.com/own-${side.name}-${i}`);
    await ask(side, own.map((url, i) => ({op: 'create', type: 'pin', id: `own_${randomUUID()}`, url, title: 'Its own ' + i})));
    await until(async () => (await traced(side)).some(e => e.event === 'qa-edits' && e.made === own.length), `the ${side.name} computer could not pin before the answer`);
    await ask(side, [{op: 'choose', choice}]);
    return own;
  }
  const hasAll = (nodes, urls) => urls.every(url => nodes.some(n => n.url === url));

  await check('a Profile with pins of its own, merged: they and its Spaces reach the Hub', async () => {
    const own = await joinWithItsOwn(merging, 'merge');
    await sees(hub, (_, all) => hasAll(all, own) && merging.spaces.every(name => all.some(n => n.type === 'space' && n.name === name)), 'the merged library did not reach the Hub', 240000);
    await sees(merging, (m, all) => m.has(pins[1]) && hasAll(all, own), 'the merged computer did not get the Hub\'s library', 240000);
    await inStep('the two libraries differ after the merge', merging);
    await quit(merging);
  });

  await check('a Profile with pins of its own, kept: it gets the Hub\'s library apart, and nothing of its own reaches the Hub', async () => {
    const own = await joinWithItsOwn(keeping, 'keep');
    await sees(keeping, m => m.has(pins[1]) && m.has(reading), 'the Hub\'s library did not arrive', 240000);
    await inStep('the two libraries differ after "keep"', keeping);
    await pause(20000);
    if ((await nodesOf(hub)).some(n => own.includes(n.url))) throw Error('what was to be kept apart reached the Hub');
    const from = (await lines(keeping.trace)).length;
    await ask(keeping, [{op: 'own-state'}]);
    const state = await until(async () => (await lines(keeping.trace)).slice(from).find(e => e.event === 'own-state'), 'the computer did not say what it kept');
    if (!hasAll(state.nodes, own)) throw Error('its own pins are not where they were: ' + JSON.stringify(state.nodes));
    await quit(keeping);
  });
}

let closing;
const close = () => closing ??= Promise.all(sides.map(stop)).finally(() => (client.other ?? hub.other)?.leave());
for (const signal of ['SIGINT', 'SIGTERM', 'SIGBREAK']) process.on(signal, () => close().finally(() => process.exit(130)));

console.log('Run folder: ' + dir);
try {
  await main();
  console.log('WINDOWS_SYNC_QA_PASS');
} catch (error) {
  process.exitCode = 1;
  console.log('FAIL ' + error.message);
  for (const side of sides) {
    const events = (await lines(side.trace)).filter(e => e.event !== 'state');
    if (events.length) console.log(`     last events of the ${side.name} computer: ` + events.slice(-12).map(e => JSON.stringify(e)).join('\n       '));
  }
} finally {
  await close();
}
