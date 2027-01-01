// Copyright 2026 Crescent Authors. MIT License.
// The accounts and sync services on this computer, for the Windows checks of Crescent Cloud (windows-cloud-sync-qa.mjs, windows-library-move-qa.mjs, windows-cloud-founding-qa.mjs): the accounts Worker (crescent-cloud/apps/accounts,
// only read) and the sync Worker (packages/cloud/worker) under local workerd behind servers on 127.0.0.1, which make no outside request. Also an account made up for a run, the native driver that stands for
// a computer of it, and the small DevTools client both checks drive their browsers with.
import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {randomBytes, randomUUID} from 'node:crypto';
import {appendFileSync, createWriteStream} from 'node:fs';
import {readdir, readFile, writeFile} from 'node:fs/promises';
import {createServer} from 'node:http';
import {builtinModules, createRequire} from 'node:module';
import {dirname, join} from 'node:path';
import {createInterface} from 'node:readline';
import {setTimeout as pause} from 'node:timers/promises';
import {fileURLToPath} from 'node:url';

const repository = join(dirname(fileURLToPath(import.meta.url)), '..');
// The deployed name of the sync service, as the local one answers to it: requests are handed to workerd in this process and never leave it.
export const SYNC = 'https://sync-dev.crescentbrowser.com';

// After a move home the sync service starts no new hosting of the vault until no request signed for the retired one could pass any more, about half an hour (packages/cloud/worker/transport.mjs).
// A check that moves a library there and back again and again cuts that to seconds, in the copy of the Worker it bundles and nowhere else.
// It also lets many computers read one library one after another, which the plans' seats do not.
const changed = (name, filter, pairs) => ({name, setup(made) {
  made.onLoad({filter}, async ({path}) => {
    let contents = await readFile(path, 'utf8');
    for (const [from, to] of pairs) {
      assert.ok(contents.includes(from), 'the sync Worker changed: ' + from);
      contents = contents.replace(from, to);
    }
    return {contents, loader: 'js'};
  });
}});
const shortRetirement = changed('short-retirement', /cloud[\\/]worker[\\/]transport\.mjs$/, [['RETIRED_SIGNATURE_MS = CLOCK_SKEW_MS;', 'RETIRED_SIGNATURE_MS = 0;'],
  ['RETIREMENT_WINDOW_MS = 2 * CLOCK_SKEW_MS + MAX_TRANSFER_MS;', 'RETIREMENT_WINDOW_MS = 15_000;'], ['now + 2 * CLOCK_SKEW_MS + (transfer ? MAX_TRANSFER_MS : 0)', 'now + 15_000']]);
const manySeats = changed('many-seats', /packages[\\/]cloud[\\/]plans\.mjs$/, [['devices: 6,', 'devices: 64,']]);

// `accounts` is the accounts app's folder, `deps` a folder with miniflare, esbuild and better-auth installed, `output` the file the Workers print to.
export async function cloudServices({accounts, deps, output, quickRetirement = false, seats = false}) {
  const installed = createRequire(join(deps, 'package.json'));
  const {build} = installed('esbuild');
  const {Miniflare} = installed('miniflare');
  const {WebSocketServer} = installed('ws');
  const {DatabaseSync} = await import('node:sqlite');

  async function bundle(entry, plugins = []) {
    const made = await build({plugins, entryPoints: [entry], bundle: true, format: 'esm', platform: 'neutral', mainFields: ['module', 'main'], conditions: ['workerd', 'worker', 'browser'],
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

  // `bindings`, `outbound` (what answers a request the accounts Worker makes out) and `assets` are for a check that sells a plan: without them the accounts service gives every account a preview of
  // Crescent Cloud, makes no request at all and serves no page.
  async function startWorkers({bindings = {}, outbound, assets} = {}) {
    const refuse = () => new Response('No outside requests in a test', {status: 599});
    const common = {compatibilityDate: '2026-07-01', compatibilityFlags: ['nodejs_compat'], outboundService: refuse};
    // (what the Workers print, the made-up confirmation mail among it, goes to a file of the run)
    const printed = createWriteStream(output);
    const handleRuntimeStdio = (out, err) => { out.pipe(printed, {end: false}); err.pipe(printed, {end: false}); };
    const mf = new Miniflare({cf: false, host: '127.0.0.1', handleRuntimeStdio, workers: [{
      ...common, name: 'crescent-sync', modules: await bundle(join(repository, 'packages/cloud/worker/index.mjs'), [...(quickRetirement ? [shortRetirement] : []), ...(seats ? [manySeats] : [])]), bindings: {SYNC_ORIGIN: SYNC},
      durableObjects: {VAULTS: {className: 'HostedVault', useSQLite: true}}, r2Buckets: ['FILES'],
    }, {
      ...common, name: 'crescent-accounts', modules: await bundle(join(accounts, 'src/index.ts')),
      bindings: {ENVIRONMENT: 'local', HOSTED_PREVIEW: true, ACCOUNTS_ORIGIN: 'http://127.0.0.1', BETTER_AUTH_SECRET: randomBytes(32).toString('hex'), ...bindings},
      ...(outbound ? {outboundService: outbound} : {}),
      d1Databases: {DB: 'crescent-accounts-qa'}, serviceBindings: {HOSTED_SYNC: {name: 'crescent-sync', entrypoint: 'AccountProvisioning'}, ASSETS: assets ?? (() => new Response('', {status: 404}))},
    }]});
    await mf.ready;
    const database = await mf.getD1Database('DB', 'crescent-accounts');
    await makeDatabase(database);
    return {mf, database, accountsWorker: await mf.getWorker('crescent-accounts')};
  }

  // A server on 127.0.0.1 in front of a Worker. close() is "the service is gone": nothing answers on the port and every connection is dropped; open() brings it back on the same port.
  // hold() keeps the next request that matches until it is released or dropped: before the Worker sees it, or (`after`) with the Worker's answer not yet sent.
  function front(forward, upgrade) {
    const open = new Set();
    const sockets = upgrade && new WebSocketServer({noServer: true});
    sockets?.on('headers', (headers, request) => { if (request.signature) headers.push('Crescent-Hub-Signature: ' + request.signature); });
    const hop = new Set(['host', 'connection', 'content-length', 'transfer-encoding', 'keep-alive', 'upgrade', 'sec-websocket-key', 'sec-websocket-version', 'sec-websocket-extensions', 'accept-encoding']);
    const kept = request => Object.fromEntries(Object.entries(request.headers).filter(([name]) => !hop.has(name)));
    const log = [], holds = [];
    let server, port = 0;
    async function start() {
      if (server?.listening) return;
      server = createServer(async (request, response) => {
        const path = request.url.split('?')[0];
        try {
          const chunks = [];
          for await (const chunk of request) chunks.push(chunk);
          const sent = Buffer.concat(chunks);
          const held = holds.findIndex(hold => hold.match(request.method, path, sent));
          const hold = held < 0 ? undefined : holds.splice(held, 1)[0];
          const wait = async () => {
            hold.arrive(`${request.method} ${path}`);
            if (await hold.released) return true;
            log.push(`${request.method} ${path} dropped`);
            response.destroy();
            return false;
          };
          if (hold && !hold.after && !await wait()) return;
          const answer = await forward(request.url, {method: request.method, headers: kept(request), redirect: 'manual', ...(chunks.length ? {body: sent} : {})});
          const body = Buffer.from(await answer.arrayBuffer());
          if (hold?.after && !await wait()) return;
          const headers = [...answer.headers].filter(([name]) => !['set-cookie', 'content-length', 'content-encoding', 'transfer-encoding'].includes(name));
          for (const cookie of answer.headers.getSetCookie()) headers.push(['set-cookie', cookie]);
          log.push(`${request.method} ${path} ${answer.status}`);
          response.writeHead(answer.status, headers.flat()).end(body);
        } catch (error) {
          log.push(`${request.method} ${path} ${error.message}`);
          if (!response.headersSent) response.writeHead(502).end();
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
      hold(match, {after = false} = {}) {
        const hold = {match, after};
        const arrived = new Promise(done => { hold.arrive = done; });
        hold.released = new Promise(done => { hold.release = done; });
        holds.push(hold);
        const forget = () => { const at = holds.indexOf(hold); if (at >= 0) holds.splice(at, 1); };
        return {arrived, release: () => { forget(); hold.release(true); }, drop: () => { forget(); hold.release(false); }};
      },
      async close() {
        if (!server?.listening) return;
        const closed = new Promise(done => server.close(done));
        for (const socket of open) socket.destroy();
        await closed;
      },
    };
  }

  return {startWorkers, front};
}

// Headless, a second command line does not reach the running browser (it ends at once and opens nothing), so a window of another Profile cannot be asked for that way. A browser started with no
// --profile-directory opens every Profile it lists as last used: this lists them all. Returns whether there is more than one, and the start is then to name none.
export async function openEveryProfile(data) {
  const file = join(data, 'Local State');
  const local = JSON.parse(await readFile(file, 'utf8').catch(() => '{}'));
  const folders = Object.keys(local.profile?.info_cache ?? {});
  if (folders.length < 2) return false;
  local.profile.last_active_profiles = folders;
  await writeFile(file, JSON.stringify(local));
  return true;
}
export async function devtools(url) {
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
      const id = ++next;
      pending.set(id, message => message.error ? fail(Error(method + ': ' + message.error.message)) : done(message.result));
      socket.send(JSON.stringify({id, method, params, ...(sessionId ? {sessionId} : {})}));
      setTimeout(() => { if (pending.delete(id)) fail(Error(method + ' did not answer')); }, 30000).unref();
    }),
  };
}

// An account made up for the run: made on the website, its address confirmed, and a computer signed in to it through the device flow (only such a session may found a library). `web` is the website's
// requests with a cookie jar, `api` what that computer asks as a signed-in computer does.
export function testAccount(origin) {
  const account = {email: `pc-qa-${randomUUID().slice(0, 8)}@example.com`, password: 'made up for this run only', installation: randomUUID(), token: '', id: ''};
  async function web(jar, path, json) {
    const headers = {Origin: origin(), ...(json ? {'Content-Type': 'application/json'} : {}), ...(jar.size ? {Cookie: [...jar].map(([k, v]) => `${k}=${v}`).join('; ')} : {})};
    const answer = await fetch(origin() + path, {method: json ? 'POST' : 'GET', headers, ...(json ? {body: JSON.stringify(json)} : {}), redirect: 'manual'});
    for (const cookie of answer.headers.getSetCookie()) {
      const [pair] = cookie.split(';');
      jar.set(pair.slice(0, pair.indexOf('=')), pair.slice(pair.indexOf('=') + 1));
    }
    const text = await answer.text();
    assert.ok(answer.status < 300, `${path}: ${answer.status} ${text.slice(0, 300)}`);
    return text ? JSON.parse(text) : {};
  }
  async function api(method, path, body) {
    const answer = await fetch(origin() + path, {method, headers: {Authorization: 'Bearer ' + account.token, 'Crescent-Installation': account.installation,
      ...(body ? {'Content-Type': 'application/json'} : {})}, ...(body ? {body: typeof body === 'string' ? body : JSON.stringify(body)} : {})});
    const text = await answer.text();
    let json = {};
    try { json = JSON.parse(text); } catch {}
    return {status: answer.status, json, text};
  }
  async function make(database) {
    const jar = new Map();
    await web(jar, '/api/auth/sign-up/email', {name: 'PC sync test', email: account.email, password: account.password, username: 'pcqa' + randomBytes(5).toString('hex'), callbackURL: '/'});
    await database.prepare('UPDATE user SET emailVerified=1 WHERE email=?').bind(account.email).run();
    await web(jar, '/api/auth/sign-in/email', {email: account.email, password: account.password});
    const code = await web(new Map(), '/api/auth/device/code', {client_id: 'crescent-desktop'});
    await web(jar, `/api/auth/device?user_code=${code.user_code}`);
    await web(jar, '/api/auth/device/approve', {userCode: code.user_code});
    await pause((code.interval ?? 5) * 1000 + 500);
    const token = await web(new Map(), '/api/auth/device/token', {client_id: 'crescent-desktop', device_code: code.device_code, grant_type: 'urn:ietf:params:oauth:grant-type:device_code'});
    account.token = token.access_token;
    account.id = (await api('GET', '/api/auth/get-session')).json.user.id;
  }
  return {account, web, api, make};
}

// crescent_hosted_replica: one process that keeps computers in memory, told what to do on stdin; the requests they make go to the sync Worker of `mf`.
export function nativeDriver(binary, output, mf) {
  const child = spawn(binary, [], {stdio: ['pipe', 'pipe', 'pipe']});
  child.stderr.pipe(createWriteStream(output));
  const lines = createInterface({input: child.stdout})[Symbol.asyncIterator]();
  let queue = Promise.resolve();
  async function one(command) {
    child.stdin.write(JSON.stringify(command) + '\n');
    for (;;) {
      const {value, done} = await lines.next();
      assert.ok(!done, `the driver stopped (see ${output})`);
      const line = JSON.parse(value);
      if ('result' in line) return line.result;
      if (!('http' in line)) { child.stdin.write('{"status":0}\n'); continue; }
      const {method, target, headers, body} = line.http;
      const sent = Object.fromEntries(Object.entries(headers).filter(([name]) => name.toLowerCase().startsWith('crescent-')));
      if (body) sent['Content-Type'] = 'application/json';
      const answer = await mf.dispatchFetch(SYNC + target, {method, headers: sent, ...(body ? {body} : {})});
      const text = await answer.text(), signature = answer.headers.get('Crescent-Hub-Signature') ?? '';
      // (the driver only says it could not believe an answer that is not signed: which answer it was is written down)
      if (answer.status >= 400 || !signature) appendFileSync(output, `${method} ${target} answered ${answer.status}${signature ? '' : ', unsigned'}: ${text.slice(0, 200)}\n`);
      child.stdin.write(JSON.stringify({status: answer.status, body: text, signature}) + '\n');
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
