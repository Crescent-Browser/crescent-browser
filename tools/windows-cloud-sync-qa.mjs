// Copyright 2026 Crescent Authors. MIT License.
// Windows only. A library on Crescent Cloud used from PCs, end to end, with everything on this computer: the accounts Worker (crescent-cloud/apps/accounts, only read) and the sync Worker
// (packages/cloud/worker) run under local workerd behind two servers on 127.0.0.1, with accounts made up for the run. A PC makes no library, so a computer that does (the native driver
// crescent_hosted_replica, the same core as a Mac's) founds one first; then real browsers use it. No host name resolves, the Workers can make no outside request, and nothing listens anywhere but 127.0.0.1.
// A build that is not official only: it reaches a sync service here by --crescent-sync-origin-qa (chromium/crescent/sync_cloud_qa.h) and is read and told what to do by --crescent-mac-sync-qa(-edits).
// What it checks:
//   1. a PC signs in on Welcome with an email and a password, asks to join and is let in;
//   2. a PC with Spaces of its own is asked to merge or keep, nothing of it is sent before the answer, and after "merge" both libraries are one;
//   3. a second Profile of the library, and pins, folders, Spaces, renames and removals both ways, with the watch socket open;
//   4. a second PC is let in by the first one, and gets the same library;
//   5. sign out and in again (the same sign-out Settings runs, asked through Welcome: Settings is native and cannot be driven here);
//   6. both browsers quit and started again; 7. the services gone for a while and back.
// Throughout: nothing of the library goes away that the run did not remove itself.
//
// Before: the driver is built (ninja -C out/Crescent crescent_hosted_replica), and a folder has the packages the Workers need:
//   npm install --prefix <deps> miniflare@4.20260730.0 esbuild@0.28.2 better-auth@1.7.14
// CRESCENT_QA_HEADLESS=1: no window is shown, for a run beside a person at the computer.
// Usage: node tools/windows-cloud-sync-qa.mjs <chrome.exe | --servers-only> <scratch folder> <crescent_hosted_replica.exe> <crescent-cloud apps/accounts folder> <deps>
// With --servers-only no browser is started: the services, the founding and a join by a second driver are checked. The run's folder is left in the scratch folder.
import assert from 'node:assert/strict';
import {execFile, spawn} from 'node:child_process';
import {randomBytes, randomUUID} from 'node:crypto';
import {createWriteStream} from 'node:fs';
import {access, mkdir, mkdtemp, readdir, readFile, rename, rm, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {builtinModules, createRequire} from 'node:module';
import {dirname, join, resolve} from 'node:path';
import {createInterface} from 'node:readline';
import {setTimeout as pause} from 'node:timers/promises';
import {fileURLToPath} from 'node:url';
import {promisify} from 'node:util';

const [browserArg, scratchArg, replicaArg, accountsArg, depsArg] = process.argv.slice(2);
if (process.platform !== 'win32' || !depsArg) {
  console.error('Usage (Windows): node tools/windows-cloud-sync-qa.mjs <chrome.exe | --servers-only> <scratch folder> <crescent_hosted_replica.exe> <accounts app folder> <deps folder>');
  process.exit(2);
}
const serversOnly = browserArg === '--servers-only';
const binary = serversOnly ? '' : resolve(browserArg);
const driverBinary = resolve(replicaArg), accounts = resolve(accountsArg), deps = resolve(depsArg);
for (const path of [binary, driverBinary, join(accounts, 'src', 'index.ts'), join(deps, 'node_modules')].filter(Boolean)) await access(path);
const repository = join(dirname(fileURLToPath(import.meta.url)), '..');
const installed = createRequire(join(deps, 'package.json'));
const {build} = installed('esbuild');
const {Miniflare} = installed('miniflare');
const {WebSocketServer} = installed('ws');
const {DatabaseSync} = await import('node:sqlite');

await mkdir(resolve(scratchArg), {recursive: true});
const dir = await mkdtemp(join(resolve(scratchArg), 'cloud-sync-qa-'));
const at = (...parts) => join(dir, ...parts);
const run = promisify(execFile);
// The deployed name of the sync service, as the local one answers to it: requests are handed to workerd in this process and never leave it.
const SYNC = 'https://sync-dev.crescentbrowser.com';

// ---- the two services ----

async function bundle(entry) {
  const made = await build({entryPoints: [entry], bundle: true, format: 'esm', platform: 'neutral', mainFields: ['module', 'main'], conditions: ['workerd', 'worker', 'browser'],
    external: ['cloudflare:*', 'node:*', ...builtinModules], nodePaths: [join(deps, 'node_modules')], write: false, logLevel: 'error'});
  // (given as a list of modules: miniflare would refuse a script whose bundle holds an import of a name made at run time, which the Workers never reach)
  return [{type: 'ESModule', path: 'worker.mjs', contents: made.outputFiles[0].text}];
}

// The accounts database as its migrations leave it: they are run in order in SQLite here, and what results is made again in the Worker's D1.
async function makeDatabase(d1) {
  const local = new DatabaseSync(':memory:');
  const folder = join(accounts, 'migrations');
  for (const file of (await readdir(folder)).filter(name => name.endsWith('.sql')).sort()) local.exec(await readFile(join(folder, file), 'utf8'));
  const schema = local.prepare("SELECT type, name, sql FROM sqlite_master WHERE sql IS NOT NULL AND name NOT LIKE 'sqlite_%' ORDER BY CASE type WHEN 'table' THEN 0 WHEN 'index' THEN 1 WHEN 'view' THEN 2 ELSE 3 END").all();
  for (const {type, name, sql} of schema) {
    await d1.prepare(sql).run();
    if (type !== 'table') continue;
    // (rows a migration puts in itself)
    for (const row of local.prepare(`SELECT * FROM "${name}"`).all()) {
      const columns = Object.keys(row);
      await d1.prepare(`INSERT INTO "${name}"(${columns.map(c => `"${c}"`)}) VALUES(${columns.map(() => '?')})`).bind(...columns.map(c => row[c])).run();
    }
  }
  local.close();
}

async function startWorkers() {
  const refuse = () => new Response('No outside requests in a test', {status: 599});
  const common = {compatibilityDate: '2026-07-01', compatibilityFlags: ['nodejs_compat'], outboundService: refuse};
  // (what the Workers print, the made-up confirmation mail among it, goes to a file of the run)
  const output = createWriteStream(at('services-output.txt'));
  const handleRuntimeStdio = (out, err) => { out.pipe(output, {end: false}); err.pipe(output, {end: false}); };
  const mf = new Miniflare({cf: false, host: '127.0.0.1', handleRuntimeStdio, workers: [{
    ...common, name: 'crescent-sync', modules: await bundle(join(repository, 'packages/cloud/worker/index.mjs')), bindings: {SYNC_ORIGIN: SYNC},
    durableObjects: {VAULTS: {className: 'HostedVault', useSQLite: true}}, r2Buckets: ['FILES'],
  }, {
    ...common, name: 'crescent-accounts', modules: await bundle(join(accounts, 'src/index.ts')),
    bindings: {ENVIRONMENT: 'local', HOSTED_PREVIEW: true, ACCOUNTS_ORIGIN: 'http://127.0.0.1', BETTER_AUTH_SECRET: randomBytes(32).toString('hex')},
    d1Databases: {DB: 'crescent-accounts-qa'}, serviceBindings: {HOSTED_SYNC: {name: 'crescent-sync', entrypoint: 'AccountProvisioning'}, ASSETS: () => new Response('', {status: 404})},
  }]});
  await mf.ready;
  const database = await mf.getD1Database('DB', 'crescent-accounts');
  await makeDatabase(database);
  return {mf, database, accountsWorker: await mf.getWorker('crescent-accounts')};
}

// A server on 127.0.0.1 in front of a Worker. close() is "the service is gone": nothing answers on the port and every connection is dropped; open() brings it back on the same port.
function front(forward, upgrade) {
  const open = new Set();
  const sockets = upgrade && new WebSocketServer({noServer: true});
  sockets?.on('headers', (headers, request) => { if (request.signature) headers.push('Crescent-Hub-Signature: ' + request.signature); });
  const hop = new Set(['host', 'connection', 'content-length', 'transfer-encoding', 'keep-alive', 'upgrade', 'sec-websocket-key', 'sec-websocket-version', 'sec-websocket-extensions', 'accept-encoding']);
  const kept = request => Object.fromEntries(Object.entries(request.headers).filter(([name]) => !hop.has(name)));
  const log = [];
  let server, port = 0;
  async function start() {
    server = createServer(async (request, response) => {
      try {
        const chunks = [];
        for await (const chunk of request) chunks.push(chunk);
        const answer = await forward(request.url, {method: request.method, headers: kept(request), redirect: 'manual', ...(chunks.length ? {body: Buffer.concat(chunks)} : {})});
        const body = Buffer.from(await answer.arrayBuffer());
        const headers = [...answer.headers].filter(([name]) => !['set-cookie', 'content-length', 'content-encoding', 'transfer-encoding'].includes(name));
        for (const cookie of answer.headers.getSetCookie()) headers.push(['set-cookie', cookie]);
        log.push(`${request.method} ${request.url.split('?')[0]} ${answer.status}`);
        response.writeHead(answer.status, headers.flat()).end(body);
      } catch (error) {
        log.push(`${request.method} ${request.url.split('?')[0]} ${error.message}`);
        response.writeHead(502).end();
      }
    });
    if (upgrade) server.on('upgrade', async (request, socket, head) => {
      socket.on('error', () => {});
      try {
        const answer = await upgrade(request.url, {headers: {...kept(request), Upgrade: 'websocket'}});
        log.push(`WATCH ${answer.status}`);
        if (answer.status !== 101 || !answer.webSocket) return socket.end(`HTTP/1.1 ${answer.status} Refused\r\nConnection: close\r\nContent-Length: 0\r\n\r\n`);
        request.signature = answer.headers.get('Crescent-Hub-Signature');
        const behind = answer.webSocket;
        sockets.handleUpgrade(request, socket, head, client => {
          behind.addEventListener('message', event => client.send(event.data));
          behind.addEventListener('close', () => client.close());
          client.on('message', data => behind.send(data.toString()));
          client.on('close', () => behind.close());
          behind.accept();
        });
      } catch (error) {
        log.push('WATCH ' + error.message);
        socket.destroy();
      }
    });
    server.on('connection', socket => { open.add(socket); socket.on('close', () => open.delete(socket)); });
    await new Promise((done, fail) => { server.once('error', fail); server.listen(port, '127.0.0.1', done); });
    port = server.address().port;
  }
  return {
    log,
    open: start,
    get origin() { return 'http://127.0.0.1:' + port; },
    async close() {
      if (!server?.listening) return;
      const closed = new Promise(done => server.close(done));
      for (const socket of open) socket.destroy();
      await closed;
    },
  };
}

// ---- the account, and the computer that made its library ----

let workers, accountsFront, syncFront, founder;
const account = {email: `pc-qa-${randomUUID().slice(0, 8)}@example.com`, password: 'made up for this run only', installation: randomUUID(), token: '', id: ''};
const PROFILE = randomUUID(), WORK = randomUUID();  // (as every browser makes them: it does not keep an id that is not one)

async function web(jar, path, json) {
  const headers = {Origin: accountsFront.origin, ...(json ? {'Content-Type': 'application/json'} : {}), ...(jar.size ? {Cookie: [...jar].map(([k, v]) => `${k}=${v}`).join('; ')} : {})};
  const answer = await fetch(accountsFront.origin + path, {method: json ? 'POST' : 'GET', headers, ...(json ? {body: JSON.stringify(json)} : {}), redirect: 'manual'});
  for (const cookie of answer.headers.getSetCookie()) {
    const [pair] = cookie.split(';');
    jar.set(pair.slice(0, pair.indexOf('=')), pair.slice(pair.indexOf('=') + 1));
  }
  const text = await answer.text();
  assert.ok(answer.status < 300, `${path}: ${answer.status} ${text.slice(0, 300)}`);
  return text ? JSON.parse(text) : {};
}

// What the founding computer asks of the accounts service, as a signed-in computer does.
async function api(method, path, body) {
  const answer = await fetch(accountsFront.origin + path, {method, headers: {Authorization: 'Bearer ' + account.token, 'Crescent-Installation': account.installation,
    ...(body ? {'Content-Type': 'application/json'} : {})}, ...(body ? {body: typeof body === 'string' ? body : JSON.stringify(body)} : {})});
  const text = await answer.text();
  let json = {};
  try { json = JSON.parse(text); } catch {}
  return {status: answer.status, json, text};
}

// An account made on the website, its address confirmed, and a computer signed in to it through the device flow (only such a session may found a library).
async function makeAccount() {
  const jar = new Map();
  await web(jar, '/api/auth/sign-up/email', {name: 'PC sync test', email: account.email, password: account.password, username: 'pcqa' + randomBytes(5).toString('hex'), callbackURL: '/'});
  await workers.database.prepare('UPDATE user SET emailVerified=1 WHERE email=?').bind(account.email).run();
  await web(jar, '/api/auth/sign-in/email', {email: account.email, password: account.password});
  const code = await web(new Map(), '/api/auth/device/code', {client_id: 'crescent-desktop'});
  await web(jar, `/api/auth/device?user_code=${code.user_code}`);
  await web(jar, '/api/auth/device/approve', {userCode: code.user_code});
  await pause((code.interval ?? 5) * 1000 + 500);
  const token = await web(new Map(), '/api/auth/device/token', {client_id: 'crescent-desktop', device_code: code.device_code, grant_type: 'urn:ietf:params:oauth:grant-type:device_code'});
  account.token = token.access_token;
  account.id = (await api('GET', '/api/auth/get-session')).json.user.id;
}

// The driver: one process that keeps computers in memory, told what to do on stdin; the requests they make are carried out here.
function driver() {
  const child = spawn(driverBinary, [], {stdio: ['pipe', 'pipe', 'pipe']});
  child.stderr.pipe(createWriteStream(at('founder-output.txt')));
  const lines = createInterface({input: child.stdout})[Symbol.asyncIterator]();
  let queue = Promise.resolve();
  async function one(command) {
    child.stdin.write(JSON.stringify(command) + '\n');
    for (;;) {
      const {value, done} = await lines.next();
      assert.ok(!done, `the driver stopped (see ${at('founder-output.txt')})`);
      const line = JSON.parse(value);
      if ('result' in line) return line.result;
      if (!('http' in line)) { child.stdin.write('{"status":0}\n'); continue; }
      const {method, target, headers, body} = line.http;
      const sent = Object.fromEntries(Object.entries(headers).filter(([name]) => name.toLowerCase().startsWith('crescent-')));
      if (body) sent['Content-Type'] = 'application/json';
      const answer = await workers.mf.dispatchFetch(SYNC + target, {method, headers: sent, ...(body ? {body} : {})});
      child.stdin.write(JSON.stringify({status: answer.status, body: await answer.text(), signature: answer.headers.get('Crescent-Hub-Signature') ?? ''}) + '\n');
    }
  }
  // (one command at a time: the lines of two would mix)
  const send = command => (queue = queue.catch(() => {}).then(() => one(command)));
  const ok = (result, label) => { assert.equal(result.ok, true, `${label}: ${JSON.stringify(result)}`); return result; };
  return {
    child,
    send,
    hosted: async (client, action, args = {}) => ok(await send({client, do: 'hosted', action, args}), `${client} ${action}`),
    call: async (client, action, args = {}) => ok(await send({client, do: 'call', action, args: JSON.stringify(args)}), `${client} ${action}`),
    sync: async (client, what = 'sync') => ok(await send({client, do: what}), `${client} ${what}`),
  };
}

const pin = (id, parent, path, title, pos = 'n') => ({op: 'node.create', id, type: 'pin', parent, pos, content: {url: 'https://example.com/' + path, title}});
const group = (type, id, parent, name, pos = 'n') => ({op: 'node.create', id, type, parent, pos, meta: {name}});
const id = (profile = PROFILE) => `${profile}_${randomUUID()}`;
const library = {home: id(), reading: id(), folder: id(), work: id(WORK), pins: [id(), id(), id(), id(WORK)], favorite: id()};
let bound;

// The founding computer changes the library and sends it.
async function change(ops) {
  await founder.sync('founder', 'pull');
  await founder.call('founder', 'command', {command: {id: 'qa-' + randomUUID(), actor: {type: 'user'}, ops}});
  await founder.sync('founder');
}

async function found() {
  const identity = await founder.hosted('founder', 'prepare', {founder: true});
  const {ok: _, ...claim} = await founder.hosted('founder', 'proof', {account: account.id, installation: account.installation});
  const claimed = await api('POST', '/api/hosted-hub', claim);
  assert.equal(claimed.status, 200, 'the founding claim: ' + claimed.text);
  assert.equal(claimed.json.vault, identity.vault);
  bound = claimed.json;
  await founder.hosted('founder', 'bind', bound);
  const profile = {local: 'Default', profile: PROFILE, name: 'Default'};
  await founder.hosted('founder', 'setup', profile);
  await founder.hosted('founder', 'recoveryKit');
  await founder.hosted('founder', 'setup', profile);
  await founder.hosted('founder', 'confirmKit', profile);
  await founder.hosted('founder', 'addProfile', {local: 'Profile 2', profile: WORK, name: 'Work'});
  await change([
    group('space', library.home, PROFILE, 'Home', 'f'), group('space', library.reading, PROFILE, 'Reading', 'm'), group('folder', library.folder, library.home, 'Recipes', 'f'),
    pin(library.pins[0], library.home, 'home', 'Home pin', 'm'), pin(library.pins[1], library.folder, 'recipe', 'A recipe'), pin(library.pins[2], library.reading, 'article', 'An article'),
    pin(library.favorite, 'fav:' + PROFILE, 'favorite', 'A Favorite'), group('space', library.work, WORK, 'Work things'), pin(library.pins[3], library.work, 'work', 'Work pin'),
  ]);
  // The preview's plan covers two devices; this run has the founder and two PCs.
  await workers.database.prepare("UPDATE hostedGrant SET plan='cloud-plus', revision=revision+1 WHERE userId=?").bind(account.id).run();
  const delivered = await api('GET', '/api/hosted-hub');
  assert.equal(delivered.status, 200, 'the plan with room for two PCs: ' + delivered.text);
}

// A computer of the library lets the next one that asks in (the founder, as a Mac in the background would).
async function approve() {
  const list = await api('GET', '/api/hosted-hub/enroll');
  const request = list.json.requests?.[0];
  if (!request) return false;
  await founder.sync('founder', 'pull');
  const {ok: _, ...answer} = await founder.hosted('founder', 'approve', {device: request.device, publicKey: request.publicKey});
  const put = await api('PUT', '/api/hosted-hub/enroll/' + request.id, answer);
  assert.equal(put.status, 200, 'letting the computer in: ' + put.text);
  return true;
}

// ---- what a library looks like ----

// The Spaces, folders and pins (with the Favorites) of the named Profiles, one line each, from the founder's tree or a browser's trace. What is in the Trash has no Profile and is left out.
function rows(nodes, profiles) {
  const byId = new Map(nodes.map(node => [node.id, node]));
  const profileOf = node => {
    for (let parent = node.parent, depth = 0; parent && depth < 16; depth++) {
      if (parent.startsWith('fav:')) return parent.slice(4);
      const up = byId.get(parent);
      if (!up) return '';
      if (up.type === 'profile') return up.id;
      parent = up.parent;
    }
    return '';
  };
  return nodes.filter(node => ['space', 'folder', 'pin'].includes(node.type) && profiles.includes(profileOf(node)))
    .map(node => [node.id, node.type, node.parent, node.type === 'pin' ? node.url ?? node.content?.url : node.name ?? node.meta?.name, node.type === 'pin' ? node.title ?? node.content?.title : ''].join(' | ')).sort();
}

// Everything the library ever held, and what the run itself removed: the difference must stay in the library.
const seen = new Set(), removed = new Set();
async function founderRows(profiles = [PROFILE, WORK]) {
  await founder.sync('founder', 'pull');
  const {nodes} = (await founder.call('founder', 'tree')).state;
  const all = rows(nodes, [PROFILE, WORK]);
  for (const row of all) seen.add(row.split(' | ')[0]);
  const held = new Set(all.map(row => row.split(' | ')[0]));
  const lost = [...seen].filter(node => !held.has(node) && !removed.has(node));
  assert.deepEqual(lost, [], 'DATA LOSS: nodes left the library that nothing in this run removed');
  return rows(nodes, profiles);
}

// ---- the browsers ----

// A test run's files are in the folder the browser marks inside its data folder, by fixed names (chromium/crescent/sync_qa_folder.h): a switch's value names nothing on Windows.
const inside = (name, file) => at(name + '-data', 'Crescent Sync QA', file);
const side = (name, spaces) => ({name, spaces, data: at(name + '-data'), trace: inside(name, 'client-trace.jsonl'), edits: inside(name, 'client-edits.json'), welcome: true});
const first = side('first-pc', ['Desk', 'Desk two']), second = side('second-pc', ['Home']);
const sides = [first, second];

// The first start of a data folder is on nothing: the browser marks it as a test run's (chromium/crescent/sync_qa_folder.h), and honours no QA switch in any other.
async function seed(pc) {
  await mkdir(pc.data, {recursive: true});
  pc.welcome = false;
  await start(pc);
  await until(() => access(inside(pc.name, 'mark')).then(() => true, () => false), `${pc.name} did not mark its data folder`, 60000);
  await stop(pc);
  pc.welcome = true;
  for (const file of [pc.trace, pc.edits]) await rm(file, {force: true});
  await mkdir(join(pc.data, 'Default'), {recursive: true});
  await writeFile(join(pc.data, 'Default', 'Preferences'), JSON.stringify({crescent: {workspace_registry: {version: 1, spaces: pc.spaces.map(name => ({id: randomUUID(), name}))}}}));
}

const switches = pc => [
  ...(process.env.CRESCENT_QA_HEADLESS ? ['--headless=new', '--disable-gpu'] : []), '--user-data-dir=' + pc.data, '--use-mock-keychain', '--no-default-browser-check', '--disable-background-networking', '--disable-component-update',
  '--media-router=0', '--disable-features=MediaRouter,DialMediaRouteProvider',  // (looking for cast devices opens a listener, which the firewall asks about)
  '--no-proxy-server', '--crescent-safe-browsing-proxy=off', '--host-resolver-rules=MAP * ^NOTFOUND, EXCLUDE 127.0.0.1, EXCLUDE localhost',
  '--remote-debugging-port=0', '--remote-debugging-address=127.0.0.1', '--enable-logging=stderr', '--crescent-import-source-root=' + at('no-other-browsers'),
  '--crescent-accounts-origin=' + accountsFront.origin, '--crescent-sync-origin-qa=' + syncFront.origin,
  '--crescent-mac-sync-qa', '--crescent-mac-sync-qa-edits', '--crescent-join-prompt-qa=allow',  // (this PC is asked about the next device that joins)
];
const environment = pc => ({...process.env, CRESCENT_CONFIG_DIR: at(pc.name + '-config')});

async function start(pc) {
  await rm(join(pc.data, 'DevToolsActivePort'), {force: true});
  const log = createWriteStream(at(pc.name + '-output.txt'), {flags: 'a'});
  const child = spawn(binary, [...switches(pc), ...(pc.welcome ? ['--force-first-run'] : ['--no-first-run', '--profile-directory=Default']), 'about:blank'],
    {stdio: ['ignore', 'pipe', 'pipe'], env: environment(pc)});
  child.stdout.pipe(log, {end: false});
  child.stderr.pipe(log, {end: false});
  pc.child = child;
  pc.exited = new Promise(done => { child.once('exit', done); child.once('error', done); });
  const [port, path] = (await until(() => readFile(join(pc.data, 'DevToolsActivePort'), 'utf8').then(text => text.includes('\n') && text, () => ''), `no DevTools of ${pc.name}`)).trim().split('\n');
  pc.devtools = await devtools(`ws://127.0.0.1:${Number(port)}${path.trim()}`);
}

async function devtools(url) {
  const socket = new WebSocket(url);
  await new Promise((done, fail) => { socket.addEventListener('open', done, {once: true}); socket.addEventListener('error', fail, {once: true}); });
  const pending = new Map();
  let next = 0;
  socket.addEventListener('message', event => {
    const message = JSON.parse(event.data);
    pending.get(message.id)?.(message);
    pending.delete(message.id);
  });
  socket.addEventListener('close', () => { for (const done of pending.values()) done({error: {message: 'closed'}}); });
  return {
    close: () => socket.close(),
    send: (method, params = {}, sessionId) => new Promise((done, fail) => {
      pending.set(++next, message => message.error ? fail(Error(method + ': ' + message.error.message)) : done(message.result));
      socket.send(JSON.stringify({id: next, method, params, ...(sessionId ? {sessionId} : {})}));
      setTimeout(() => { if (pending.delete(next)) fail(Error(method + ' did not answer')); }, 30000).unref();
    }),
  };
}

const running = child => child && child.exitCode === null && child.signalCode === null;

// Closes the browser as quitting does (it saves), then ends whatever is left of its processes.
async function stop(pc) {
  const child = pc.child;
  if (!child) return;
  pc.welcomePage = undefined;
  if (running(child) && pc.devtools) {
    await Promise.race([pc.devtools.send('Browser.close').catch(() => {}), pause(20000)]);  // (a connection that is gone never answers)
    await Promise.race([pc.exited, pause(20000)]);
  }
  pc.devtools?.close();
  if (running(child)) {
    await run('taskkill', ['/PID', String(child.pid), '/T', '/F']).catch(() => {});
    await Promise.race([pc.exited, pause(10000)]);
  }
  pc.child = undefined;
  await pause(3000);  // (its other processes let go of the folder)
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
const welcomeSays = pc => page(pc, "JSON.stringify({step: window.crescentWelcome?.step, title: document.getElementById('title-11').textContent, message: document.getElementById('client-message').textContent, setup: document.getElementById('setup-message').textContent})").catch(() => 'nothing');
const welcomeUntil = (pc, expression, why, ms) => until(() => page(pc, expression), async () => `${why}; Welcome of ${pc.name}: ${await welcomeSays(pc)}`, ms);

// The check and the sending in one step: a look at the account that starts between the two would drop the form.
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

const lines = async file => (await readFile(file, 'utf8').catch(() => '')).split('\n').slice(0, -1).filter(Boolean).map(line => { try { return JSON.parse(line); } catch { return {}; } });
const nodesOf = async pc => (await lines(pc.trace)).filter(e => e.event === 'state').at(-1)?.nodes;

async function ask(pc, edits) {
  await until(() => access(pc.edits).then(() => false, () => true), `${pc.name} did not take the last changes`);
  await writeFile(pc.edits + '.tmp', JSON.stringify(edits));
  await rename(pc.edits + '.tmp', pc.edits);
}
const sees = (pc, test, why, ms) => until(async () => { const nodes = await nodesOf(pc); return nodes && test(new Map(nodes.map(n => [n.id, n])), nodes) && nodes; }, why, ms);
const cloudSees = (test, why, ms) => until(async () => { await founderRows(); const {nodes} = (await founder.call('founder', 'tree')).state; return test(new Map(nodes.map(n => [n.id, n])), nodes) && nodes; }, why, ms);

async function inStep(pc, why, profiles = [PROFILE, WORK], ms) {
  let last;
  await until(async () => {
    const nodes = await nodesOf(pc);
    if (!nodes) return false;
    last = {cloud: await founderRows(profiles), pc: rows(nodes, profiles)};
    return JSON.stringify(last.cloud) === JSON.stringify(last.pc);
  }, () => {
    const only = (a, b) => a.filter(row => !b.includes(row));
    return `${why}${last ? `\n    only in Crescent Cloud: ${JSON.stringify(only(last.cloud, last.pc))}\n    only on ${pc.name}: ${JSON.stringify(only(last.pc, last.cloud))}` : ''}`;
  }, ms);
}

// A browser window of the Profile, so that its library can be read while Welcome is in front.
const openWindow = pc => pc.devtools.send('Target.createTarget', {url: 'about:blank', newWindow: true});

async function check(name, body) {
  const started = Date.now();
  await body();
  console.log(`PASS ${name} (${Math.round((Date.now() - started) / 1000)} s)`);
}

// ---- the runs ----

async function services() {
  await check('the local accounts and sync services start on 127.0.0.1', async () => {
    workers = await startWorkers();
    accountsFront = front((url, init) => workers.accountsWorker.fetch(accountsFront.origin + url, init));
    syncFront = front((url, init) => workers.mf.dispatchFetch(SYNC + url, init), (url, init) => workers.mf.dispatchFetch(SYNC + url, init));
    await accountsFront.open();
    await syncFront.open();
    assert.equal((await (await fetch(accountsFront.origin + '/healthz')).json()).ok, true);
  });
  await check('a made-up account, and a computer of it makes the library on Crescent Cloud', async () => {
    await makeAccount();
    founder = driver();
    await found();
    const held = await founderRows();
    assert.equal(held.length, 9, 'the library as made: ' + JSON.stringify(held));
  });
}

// --servers-only: a second driver does what a PC does, through the servers the browsers would use, and the watch socket is opened as theirs is.
async function withoutBrowsers() {
  await check('the account is told its library is on Crescent Cloud', async () => {
    const answer = await api('POST', '/api/hub-setup', {action: 'lookup'});
    console.log('     hub-setup: ' + answer.text);
    assert.equal(answer.json.hosting, 'cloud', answer.text);
    assert.equal(answer.json.role, 'client', answer.text);
  });
  await check('a second computer is let in and reads the library', async () => {
    const identity = await founder.hosted('second', 'prepare');
    const asked = await api('POST', '/api/hosted-hub/enroll', {device: identity.device, publicKey: identity.publicKey, nonce: identity.nonce});
    assert.equal(asked.status, 200, asked.text);
    assert.equal(await approve(), true, 'no request was listed');
    const answer = await api('GET', '/api/hosted-hub/enroll/' + asked.json.id);
    assert.equal(answer.json.state, 'ready', answer.text);
    await founder.hosted('second', 'bind', bound);
    const accepted = await founder.hosted('second', 'accept', answer.json);
    assert.equal(accepted.complete, true, JSON.stringify(accepted));
    await founder.sync('second', 'pull');
    const {nodes} = (await founder.call('second', 'tree')).state;
    assert.deepEqual(rows(nodes, [PROFILE, WORK]), await founderRows());
  });
  await check('the watch socket opens through the server, signed, and tells of a change', async () => {
    const watch = await founder.sync('second', 'watch');
    const headers = {...watch.headers, Connection: 'Upgrade', Upgrade: 'websocket', 'Sec-WebSocket-Version': '13', 'Sec-WebSocket-Key': randomBytes(16).toString('base64')};
    const {request} = await import('node:http');
    const {socket, signature} = await new Promise((done, fail) => {
      const made = request(syncFront.origin + watch.target, {headers});
      made.on('upgrade', (answer, socket) => done({socket, signature: answer.headers['crescent-hub-signature']}));
      made.on('response', answer => fail(Error('the watch was refused: ' + answer.statusCode)));
      made.on('error', fail);
      made.end();
    });
    let heard = '';
    socket.on('data', data => { heard += data.toString('latin1'); });
    await founder.sync('second', 'pull');
    assert.equal((await founder.send({client: 'second', do: 'upgrade', signature})).ok, true, 'the upgrade\'s signature');
    await change([pin(id(), library.home, 'watched', 'Told over the socket', 't')]);
    for (let i = 0; i < 100 && !heard.includes('changed'); i++) await pause(100);
    socket.destroy();
    assert.match(heard, /changed/);
  });
  await check('the services gone and back on the same ports', async () => {
    await syncFront.close();
    await assert.rejects(fetch(syncFront.origin + '/'));
    await syncFront.open();
    assert.ok((await fetch(syncFront.origin + '/')).status);
  });
}

async function join_(pc, approver) {
  await start(pc);
  await signIn(pc);
  await welcomeUntil(pc, 'window.crescentWelcome?.step === 11', 'Welcome did not go to the library');
  await openWindow(pc);
  if (approver === 'founder') await until(approve, `${pc.name} never asked to join`, 180000);
}

// The first start of a data folder, on nothing: the browser marks it. Without the mark no QA switch is honoured.
async function mark(pc) {
  await mkdir(pc.data, {recursive: true});
  const welcome = pc.welcome;
  pc.welcome = false;
  await start(pc);
  await until(() => access(join(pc.data, 'Crescent Sync QA', 'mark')).then(() => true, () => false), `${pc.name} did not mark its data folder`, 60000);
  await stop(pc);
  pc.welcome = welcome;
  for (const file of [pc.trace, pc.edits]) await rm(file, {force: true});
}

async function withBrowsers() {
  await mkdir(at('no-other-browsers'), {recursive: true});
  for (const pc of sides) { await mark(pc); await seed(pc); }
  const choiceShown = "!document.getElementById('mac-sync-choice').hidden && !document.getElementById('client-continue').hidden";

  await check('the first PC signs in with email and password, asks to join and is let in', async () => {
    await join_(first, 'founder');
  });

  await check('it has Spaces of its own, so it is asked, and nothing of it is sent before the answer', async () => {
    await welcomeUntil(first, choiceShown, 'the merge or keep question never came', 180000);
    await pause(45000);  // (longer than one pull)
    const held = await founderRows();
    assert.equal(held.length, 9, 'the library changed before the answer: ' + JSON.stringify(held));
    assert.equal(await page(first, "!document.getElementById('mac-sync-choice').hidden"), true, 'the question went away by itself');
  });

  await check('"merge": the library arrives and the PC\'s own Spaces join it', async () => {
    await page(first, "document.querySelector('input[name=\"mac-sync-choice\"][value=\"merge\"]').checked = true; true");
    await welcomeUntil(first, choiceShown, 'the question is gone');
    // (Continue is what answers: merge is what is selected.)
    await page(first, "document.getElementById('client-continue').click(); true");
    await sees(first, m => m.has(library.home) && m.has(library.folder) && library.pins.slice(0, 3).every(p => m.has(p)) && m.has(library.favorite), 'the library did not arrive', 240000);
    await cloudSees((m, nodes) => ['Desk', 'Desk two'].every(name => nodes.filter(n => n.type === 'space' && n.meta?.name === name).length === 1), 'the PC\'s own Spaces did not reach Crescent Cloud', 240000);
    await inStep(first, 'the first Profile differs after the merge', [PROFILE]);
  });

  await check('the library\'s second Profile is on the PC', async () => {
    const has = async () => (await nodesOf(first))?.some(n => n.id === library.work);
    for (let i = 0; i < 40 && !await has(); i++) await pause(1000);
    if (!await has()) {
      console.log('     (it was not made by itself; added as Settings does)');
      await ask(first, [{op: 'add-profile-window', remote: WORK}]);
    }
    await sees(first, m => m.has(library.work) && m.has(library.pins[3]), 'the second Profile did not arrive', 240000);
    await inStep(first, 'the libraries differ with both Profiles');
  });

  await check('the watch socket is open', async () => {
    await until(async () => (await lines(first.trace)).some(e => e.event === 'hosted-watch' && e.state === 'opened'), () => 'the watch never opened; the sync server saw: ' + syncFront.log.filter(l => l.startsWith('WATCH')).slice(-5).join(', '));
  });

  const made = {space: id(), folder: id(), pin: id()};
  await check('a Space, a folder and a pin made on the PC arrive in Crescent Cloud', async () => {
    await ask(first, [{op: 'create', type: 'space', id: made.space, parent: PROFILE, name: 'Made on the PC'}]);
    await ask(first, [{op: 'create', type: 'folder', id: made.folder, parent: made.space, name: 'PC folder'},
      {op: 'create', type: 'pin', id: made.pin, parent: made.folder, url: 'https://example.com/from-pc', title: 'From the PC'}]);
    await cloudSees(m => m.get(made.pin)?.content?.url === 'https://example.com/from-pc', 'they did not arrive');
    await inStep(first, 'the libraries differ after the PC\'s new things');
  });

  const theirs = {space: id(), folder: id(), pin: id()};
  await check('a Space, a folder and a pin made elsewhere arrive on the PC, soon', async () => {
    const started = Date.now();
    await change([group('space', theirs.space, PROFILE, 'Made elsewhere', 'w'), group('folder', theirs.folder, theirs.space, 'Folder from elsewhere'), pin(theirs.pin, theirs.folder, 'elsewhere', 'From elsewhere')]);
    await sees(first, m => m.has(theirs.pin), 'they did not arrive');
    console.log(`     arrived after ${Math.round((Date.now() - started) / 1000)} s`);
    await inStep(first, 'the libraries differ after the new things from elsewhere');
  });

  await check('renames and removals go both ways', async () => {
    await ask(first, [{op: 'rename', type: 'space', id: library.reading, name: 'Reading (renamed on the PC)'}]);
    await cloudSees(m => m.get(library.reading)?.meta?.name === 'Reading (renamed on the PC)', 'the PC\'s rename did not arrive');
    await change([{op: 'node.setContent', id: library.pins[0], content: {url: 'https://example.com/home', title: 'Renamed elsewhere'}}]);
    await sees(first, m => m.get(library.pins[0])?.title === 'Renamed elsewhere', 'the other rename did not arrive');
    removed.add(made.pin);
    await ask(first, [{op: 'remove', type: 'pin', id: made.pin}]);
    await cloudSees((m, nodes) => !rows(nodes, [PROFILE]).some(row => row.startsWith(made.pin)), 'the PC\'s removal did not arrive');
    removed.add(theirs.pin);
    await change([{op: 'node.trash', id: theirs.pin}]);
    await sees(first, m => !m.has(theirs.pin), 'the other removal did not arrive');
    await inStep(first, 'the libraries differ after renames and removals');
  });

  await check('a second PC signs in and the first PC lets it in by itself', async () => {
    await join_(second, 'the first PC');
    await sees(second, m => m.has(library.home) && m.has(made.folder), 'the second PC did not get the library', 300000);
    assert.equal(await page(second, "document.getElementById('mac-sync-choice').hidden"), true, 'a new Profile was asked to merge or keep');
    await inStep(second, 'the second PC differs', [PROFILE]);
    const one = id();
    await ask(second, [{op: 'create', type: 'pin', id: one, parent: library.home, url: 'https://example.com/from-second-pc', title: 'From the second PC'}]);
    await sees(first, m => m.has(one), 'the second PC\'s pin did not reach the first', 240000);
    await inStep(first, 'the first PC differs after the second one\'s pin');
  });

  // Quits the PC and starts it with setup done (what Welcome's last step writes), with a window of every Profile, so that each can be read: with Welcome on screen there is no place for the library.
  const restart = async pc => {
    await stop(pc);
    const file = join(pc.data, 'Default', 'Preferences');
    const preferences = JSON.parse(await readFile(file, 'utf8'));
    preferences.crescent = {...preferences.crescent, onboarding: {...preferences.crescent?.onboarding, completed: true}};
    await writeFile(file, JSON.stringify(preferences));
    pc.welcome = false;
    await start(pc);
    const folders = Object.keys(JSON.parse(await readFile(join(pc.data, 'Local State'), 'utf8')).profile?.info_cache ?? {}).filter(folder => folder !== 'Default');
    for (const folder of folders) spawn(binary, [...switches(pc), '--profile-directory=' + folder, 'about:blank'], {stdio: 'ignore', env: environment(pc)});
  };

  await check('the first PC signs out, keeping its library, and signs in again', async () => {
    const before = await founderRows();
    // Welcome's sign-out button is on step 11, which the page has left: what the button sends to the browser is sent here, again if a check of the account was under way.
    const from = accountsFront.log.length;
    await until(async () => {
      await page(first, "chrome.send('accountSetup', ['qa-sign-out', 'signOut']); true");
      await pause(5000);
      return accountsFront.log.slice(from).some(l => l.startsWith('POST /api/auth/sign-out 200'));
    }, async () => `the PC did not sign out: ${await welcomeSays(first)}`);
    // (Welcome begins with the account again.)
    await stop(first);
    await start(first);
    assert.deepEqual(await founderRows(), before, 'signing out changed the library');
    const away = id();
    await change([pin(away, library.home, 'while-signed-out', 'Made while the PC was signed out', 'x')]);
    const traced = (await lines(first.trace)).length;
    await signIn(first);
    await until(async () => {
      if (await approve()) console.log('     (it asked to join again, and was let in)');
      return (await lines(first.trace)).slice(traced).some(e => e.event === 'pull' && e.ok);
    }, async () => `the PC did not come back: ${await welcomeSays(first)}`, 240000);
    await restart(first);
    await sees(first, m => m.has(away), 'what was made while the PC was signed out did not arrive', 240000);
    await inStep(first, 'the libraries differ after signing in again');
    await inStep(second, 'the second PC differs after the first signed in again', [PROFILE]);
  });

  await check('both browsers quit and started again are still in step', async () => {
    const before = await founderRows();
    for (const pc of sides) {
      const traced = (await lines(pc.trace)).length;
      await restart(pc);
      await until(async () => (await lines(pc.trace)).slice(traced).some(e => e.event === 'state'), `${pc.name} did not sync again`, 180000);
    }
    await inStep(first, 'the first PC differs after the restart');
    await inStep(second, 'the second PC differs after the restart', [PROFILE]);
    assert.deepEqual(await founderRows(), before, 'the library changed across the restart');
    const after = id();
    await ask(first, [{op: 'create', type: 'pin', id: after, parent: library.home, url: 'https://example.com/after-restart', title: 'After the restart'}]);
    await sees(second, m => m.has(after), 'a pin made after the restart did not reach the second PC', 240000);
  });

  await check('the services gone for a while and back', async () => {
    await accountsFront.close();
    await syncFront.close();
    const offline = id();
    // The PC tells what it has only after it has heard the service, so here it is the change itself that is waited for.
    const traced = (await lines(first.trace)).length;
    await ask(first, [{op: 'create', type: 'pin', id: offline, parent: library.home, url: 'https://example.com/while-away', title: 'Made while the services were gone'}]);
    await until(async () => (await lines(first.trace)).slice(traced).some(e => e.event === 'qa-edits' && e.made === 1), 'the PC could not add a pin without the services');
    await pause(45000);
    assert.equal((await founderRows()).some(row => row.startsWith(offline)), false);
    await accountsFront.open();
    await syncFront.open();
    await cloudSees(m => m.has(offline), 'what was made meanwhile did not reach Crescent Cloud', 300000);
    const back = id();
    await change([pin(back, library.home, 'services-are-back', 'The services are back', 'y')]);
    await sees(first, m => m.has(back), 'the first PC does not hear Crescent Cloud again', 300000);
    await sees(second, m => m.has(back), 'the second PC does not hear Crescent Cloud again', 300000);
    await inStep(first, 'the libraries differ after the services came back');
  });
}

let closing;
const close = () => closing ??= (async () => {
  await Promise.all(sides.map(stop));
  founder?.child.kill();
  await accountsFront?.close();
  await syncFront?.close();
  await workers?.mf.dispose();
})();
for (const signal of ['SIGINT', 'SIGTERM', 'SIGBREAK']) process.on(signal, () => close().finally(() => process.exit(130)));

console.log('Run folder: ' + dir);
try {
  await services();
  await (serversOnly ? withoutBrowsers() : withBrowsers());
  console.log(serversOnly ? 'WINDOWS_CLOUD_SYNC_QA_SERVERS_PASS' : 'WINDOWS_CLOUD_SYNC_QA_PASS');
} catch (error) {
  process.exitCode = 1;
  console.log('FAIL ' + error.message);
  for (const pc of serversOnly ? [] : sides) {
    console.log(`     last events of ${pc.name}: ` + (await lines(pc.trace)).filter(e => e.event !== 'state').slice(-12).map(e => JSON.stringify(e)).join('\n       '));
  }
  for (const [name, server] of [['accounts', accountsFront], ['sync', syncFront]]) console.log(`     last requests to ${name}: ` + (server?.log.slice(-12).join(', ') ?? ''));
} finally {
  await close();
}
