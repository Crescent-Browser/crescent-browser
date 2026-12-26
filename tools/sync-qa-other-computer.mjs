// Copyright 2026 Crescent Authors. MIT License.
// macOS. The joined computer of tools/windows-sync-qa.mjs on another machine: this runs there, keeps one throwaway headless test browser, and carries its connection to the test Hub on the Windows PC, so that both
// browsers still speak to 127.0.0.1 only. The PC connects to this (never the other way: it then needs no opening in its firewall), with a secret that both read from a file.
// What it can be asked: start, stop and kill that one browser with the switches below, give it a join code and a list of changes, and read its trace. Nothing else: no command, no path and no other address comes
// from the connection. The tunnel leads to the PC's Hub and is offered on this machine's 127.0.0.1 only, while it is asked for.
// Usage: node tools/sync-qa-other-computer.mjs <browser binary> <new scratch folder> <file with the secret> <this machine's private address> <port>
// It ends when the PC says so, or after an hour without a word from it.
import {randomUUID, timingSafeEqual} from 'node:crypto';
import {access, mkdir, open, readFile, rename, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:net';
import {hostname} from 'node:os';
import {join, resolve} from 'node:path';
import {createInterface} from 'node:readline';
import {launchTestBrowser, markTestDataFolder} from './chromium-test-process.mjs';

const [binary, folder, secretFile, address, port] = process.argv.slice(2);
if (process.platform !== 'darwin' || !port) {
  console.error('Usage (macOS): node tools/sync-qa-other-computer.mjs <browser binary> <new scratch folder> <file with the secret> <this machine\'s private address> <port>');
  process.exit(2);
}
if (!/^(10\.|192\.168\.|172\.(1[6-9]|2\d|3[01])\.|100\.(6[4-9]|[7-9]\d|1[01]\d|12[0-7])\.)/.test(address)) throw Error('Give a private address of this machine (a tailnet\'s, or the local network\'s).');
const secret = Buffer.from((await readFile(secretFile, 'utf8')).trim());
if (secret.length < 32) throw Error('The secret is too short.');
await access(binary);
const dir = resolve(folder);
await mkdir(dir, {recursive: false, mode: 0o700});  // (a new one: nothing of an earlier run, and nothing of a person's)
const data = join(dir, 'data'), files = {code: join(dir, 'join-code.txt'), trace: join(dir, 'client-trace.jsonl'), edits: join(dir, 'client-edits.json')};
await mkdir(join(data, 'Default'), {recursive: true, mode: 0o700});
await mkdir(join(dir, 'config'), {mode: 0o700});
await markTestDataFolder(data);
await writeFile(join(data, 'Default', 'Preferences'), JSON.stringify({crescent: {onboarding: {completed: true}, workspace_registry: {version: 1, spaces: [{id: randomUUID(), name: 'Home'}]}}}));

let browser, ended = true;
const exists = file => access(file).then(() => true, () => false);
const actions = {
  async hello() { return {name: hostname().replace(/\.local$/, ''), platform: process.platform}; },
  async start() {
    if (browser) throw Error('it runs already');
    await rm(join(data, 'DevToolsActivePort'), {force: true});
    ended = false;
    // (No Profile is named: each start opens the ones that were open, as a person's does.)
    browser = launchTestBrowser(binary, data, null, null, ['--crescent-join-hub-qa', '--crescent-join-hub-qa-pair=' + files.code, '--crescent-mac-sync-qa=' + files.trace,
      '--crescent-mac-sync-qa-edits=' + files.edits, '--headless=new', '--disable-component-update', '--media-router=0', '--disable-features=MediaRouter,DialMediaRouteProvider,MacAppCodeSignClone',
      '--host-resolver-rules=MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost', '--enable-logging=stderr'], ['about:blank'], {...process.env, CRESCENT_CONFIG_DIR: join(dir, 'config')});
    const this_one = browser;
    this_one.exited.then(() => { if (browser === this_one) ended = true; });
    return {};
  },
  async stop() { const was = browser; browser = undefined; await was?.stop(); if (was) await writeFile(join(dir, 'client-output.txt'), was.output(), {flag: 'a'}); return {}; },
  async kill() { const was = browser; browser = undefined; await was?.kill(); if (was) await writeFile(join(dir, 'client-output.txt'), was.output(), {flag: 'a'}); return {}; },
  async code({text}) { await writeFile(files.code, String(text), {mode: 0o600}); return {}; },
  async edits({text}) {
    if (await exists(files.edits)) return {taken: false};
    await writeFile(files.edits + '.tmp', JSON.stringify(JSON.parse(text)));
    await rename(files.edits + '.tmp', files.edits);
    return {taken: true};
  },
  // What the trace has from byte `from` on, and whether the browser is there and the last changes were taken.
  async look({from}) {
    let text = '';
    const file = await open(files.trace, 'r').catch(() => null);
    if (file) {
      const {size} = await file.stat(), length = Math.min(Math.max(0, size - Number(from)), 4 << 20);
      if (length) { const {buffer, bytesRead} = await file.read(Buffer.alloc(length), 0, length, Number(from)); text = buffer.subarray(0, bytesRead).toString('base64'); }
      await file.close();
    }
    return {text, running: !!browser && !ended, pending: await exists(files.edits)};
  },
  async quit() { setTimeout(finish, 200); return {}; },
};

// ---- the tunnel: connections the PC keeps ready, each given to one connection of the test browser ----
const ready = [], waiting = [];
let door, doorAt = 0;  // the listener on 127.0.0.1, at the port the Hub has on the PC
function join2(near, far) {
  for (const [a, b] of [[near, far], [far, near]]) { a.pipe(b); a.on('error', () => b.destroy()); a.on('close', () => b.destroy()); }
  far.write('go\n');
  near.resume();
}
function pair() { while (ready.length && waiting.length) { const near = waiting.shift(); if (near.destroyed) continue; join2(near, ready.shift()); } }
async function openDoor(at) {
  if (doorAt === at) return;
  door?.close();  // (the Hub came back at another port: the connections kept ready for the old one lead nowhere)
  for (const old of ready.splice(0)) old.destroy();
  doorAt = at;
  door = createServer({pauseOnConnect: true}, near => { near.on('error', () => {}); waiting.push(near); pair(); });
  await new Promise((done, fail) => { door.once('error', error => { doorAt = 0; fail(error); }); door.listen(at, '127.0.0.1', done); });
}

let heard = Date.now();
const server = createServer(socket => {
  socket.on('error', () => {});
  socket.setNoDelay(true);
  const late = setTimeout(() => socket.destroy(), 5000);
  let head = Buffer.alloc(0);
  const first = chunk => {
    head = Buffer.concat([head, chunk]);
    const end = head.indexOf(10);
    if (end < 0) { if (head.length > 1024) socket.destroy(); return; }
    socket.off('data', first);
    socket.pause();
    if (head.length > end + 1) socket.unshift(head.subarray(end + 1));  // (what came with the first line)
    clearTimeout(late);
    let hello;
    try { hello = JSON.parse(head.subarray(0, end)); } catch { return socket.destroy(); }
    const given = Buffer.from(String(hello?.secret ?? ''));
    if (given.length !== secret.length || !timingSafeEqual(given, secret)) return socket.destroy();
    heard = Date.now();
    if (hello.kind === 'tunnel' && Number.isInteger(hello.port) && hello.port > 1023 && hello.port < 65536) {
      socket.on('close', () => { const i = ready.indexOf(socket); if (i >= 0) ready.splice(i, 1); });
      openDoor(hello.port).then(() => { ready.push(socket); pair(); }, () => socket.destroy());
      return;
    }
    if (hello.kind !== 'ask') return socket.destroy();
    createInterface({input: socket}).on('line', async line => {
      heard = Date.now();
      let id, answer;
      try { const asked = JSON.parse(line); id = asked.id; if (!Object.hasOwn(actions, asked.op)) throw Error('unknown'); answer = await actions[asked.op](asked); } catch (error) { answer = {error: error.message}; }
      if (!socket.destroyed) socket.write(JSON.stringify({id, ...answer}) + '\n');
    });
  };
  socket.on('data', first);
});
let finishing;
function finish() {
  finishing ??= (async () => { server.close(); door?.close(); await actions.stop().catch(() => {}); console.log('ended'); process.exit(); })();
}
for (const signal of ['SIGINT', 'SIGTERM', 'SIGHUP']) process.on(signal, finish);
// The browser runs on its own: whatever ends this takes it along.
for (const failure of ['uncaughtException', 'unhandledRejection']) process.on(failure, error => { console.error(error); process.exitCode = 1; finish(); });
setInterval(() => { if (Date.now() - heard > 3600000) finish(); }, 60000);
server.listen(Number(port), address, () => console.log(`waiting for the PC at ${address}:${port}; the run is in ${dir}`));
