// Copyright 2026 Crescent Authors. MIT License.
// The phone's client (ios/Packages/CrescentCore) against this Worker under local workerd, with the native driver as the computer: a hosted desktop replica
// that sets up the vault and approves the phone, the move of the whole Hub between Crescent Cloud and that computer, and the computer's own Hub. Not part of
// `npm test`: it needs that driver built by CMake, and macOS with Swift.
//   cmake -S native/core/sync -B build/sync -G Ninja && cmake --build build/sync --target crescent_hosted_replica
//   CRESCENT_HOSTED_REPLICA=$PWD/build/sync/crescent_hosted_replica node --test packages/cloud/worker/phone-interop.test.mjs
// CRESCENT_SWIFT_SCRATCH, when set, is where Swift builds. This file plays the accounts service (it provisions the vault, carries the approval, books the
// moves and publishes their receipts) and puts the Worker and the computer's Hub on one local port for the phone, which runs as HostedWorkerTests. No hosted
// resource is used.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { randomUUID } from 'node:crypto';
import { createServer } from 'node:http';
import { createInterface } from 'node:readline';
import test from 'node:test';
import { fileURLToPath } from 'node:url';
import { build } from 'esbuild';
import { Miniflare } from 'miniflare';
import { WebSocketServer } from 'ws';          // (Miniflare's own dependency)
import { accountsService, paid } from './accounts-stand-in.mjs';

const binary = process.env.CRESCENT_HOSTED_REPLICA;
const origin = 'https://sync.crescentbrowser.com';
const accountId = 'account-phone-interop';
const installation = randomUUID();          // the computer that moves the library

async function worker() {
  const script = await build({ entryPoints: [fileURLToPath(new URL('index.mjs', import.meta.url))], bundle: true, format: 'esm',
    platform: 'neutral', external: ['cloudflare:*', 'node:*'], write: false });
  const mf = new Miniflare({
    cf: false,
    workers: [{
      name: 'crescent-sync', modules: true, script: script.outputFiles[0].text, compatibilityDate: '2026-07-01',
      compatibilityFlags: ['nodejs_compat'], bindings: { SYNC_ORIGIN: origin },
      durableObjects: { VAULTS: { className: 'HostedVault', useSQLite: true } }, r2Buckets: ['FILES'],
    }, {
      name: 'accounts', modules: true, compatibilityDate: '2026-07-01',
      serviceBindings: { SYNC: { name: 'crescent-sync', entrypoint: 'AccountProvisioning' } },
      script: `export default { async fetch(request, env) {
        const input = await request.json();
        const call = new URL(request.url).pathname.slice(1);
        return Response.json(await env.SYNC[call](input));
      } };`,
    }],
  });
  await mf.ready;
  const accounts = await mf.getWorker('accounts');
  const rpc = async (call, input) => (await accounts.fetch('https://accounts.test/' + call, { method: 'POST', body: JSON.stringify(input) })).json();
  return { mf, rpc };
}

// The computer. `run` sends the driver one command, serves what it asks of the service and of the accounts service meanwhile, and resolves with the result;
// one command at a time.
function computer(mf, accounts) {
  const child = spawn(binary, [], { stdio: ['pipe', 'pipe', 'inherit'] });
  const lines = createInterface({ input: child.stdout })[Symbol.asyncIterator]();
  const write = value => child.stdin.write(JSON.stringify(value) + '\n');
  const log = [];          // what the computer asked and was answered, for a failure to show
  let last = Promise.resolve();
  async function serve(command) {
    write(command);
    for (;;) {
      const { value, done } = await lines.next();
      assert.ok(!done, 'The native driver stopped');
      const line = JSON.parse(value);
      if ('result' in line) return line.result;
      if ('accounts' in line) {
        const answer = await accounts.ask(line.accounts);
        log.push(`${line.accounts.action} ${answer.status} ${JSON.stringify(answer.body)}`);
        write(answer);
        continue;
      }
      if ('lookup' in line) {
        write(accounts.lookup());
        continue;
      }
      if ('handover' in line) {
        write(accounts.handover(line.handover));
        continue;
      }
      const { method, target, headers, body } = line.http;
      const sent = Object.fromEntries(Object.entries(headers).filter(([name]) => name.toLowerCase().startsWith('crescent-')));
      if (body) sent['Content-Type'] = 'application/json';
      const response = await mf.dispatchFetch(origin + target, { method, headers: sent, ...(body ? { body } : {}) });
      const text = await response.text();
      log.push(`${method} ${target.replace(/^\/v2\/vaults\/[^/]+/, '')} ${response.status} ${text.slice(0, 160)}`);
      write({ status: response.status, body: text, signature: response.headers.get('Crescent-Hub-Signature') ?? '' });
    }
  }
  const run = command => (last = last.catch(() => {}).then(() => serve(command)));
  return { child, run, log };
}

const crescentHeaders = headers => Object.fromEntries(Object.entries(headers)
  .filter(([name]) => name.startsWith('crescent-') || name === 'content-type'));
const body = async request => {
  const chunks = [];
  for await (const chunk of request) chunks.push(chunk);
  return Buffer.concat(chunks);
};
const ok = result => { assert.equal(result.ok, true, JSON.stringify(result)); return result; };

// A library the computer made, at Crescent Cloud or on the computer itself, and a local port where the phone finds the Worker (under /v2/vaults/), the
// computer's Hub (under /v2/, while the library is there) and, under /test/, what it asks of the computer and of the accounts service.
async function world(t, { bornAt }) {
  const cloud = await worker();
  const accounts = accountsService({ rpc: (path, input) => cloud.rpc(path.slice(1), input) }, { accountId, installation });
  const { child, run, log } = computer(cloud.mf, accounts);
  const client = bornAt === 'cloud' ? 'founder' : 'mac';
  const on = (action, more = {}) => run({ client, do: action, ...more });
  const hosted = (action, args = {}) => on('hosted', { action, args });
  const call = (action, args = {}) => on('call', { action, args: JSON.stringify(args) });
  const hub = (action, args = {}) => on('hub', { action, args });
  const move = (action, more = {}) => on('move', { action, account: accountId, installation, ...more });
  const command = (id, op) => ({ command: { id: 'command-' + id, actor: { type: 'user' }, ops: [op] } });
  const pin = id => command(id, { op: 'node.create', id, type: 'pin', parent: 'fav:profile1', pos: 't',
    content: { url: 'https://example.com/' + id, title: id } });

  let vault, bound, membership = [], pairing, entitlement = paid();
  let atHome = bornAt === 'computer';
  if (bornAt === 'cloud') {
    const identity = ok(await hosted('prepare', { founder: true }));
    ok(await hosted('proof', { account: accountId, installation: 'installation-hash' }));
    const grant = await cloud.rpc('provision', { accountId, vault: identity.vault, founder: identity.device, entitlement });
    assert.equal(grant.ok, true, JSON.stringify(grant));
    vault = grant.vault;
    accounts.founders.set(vault, identity.device);
    bound = { vault, hubPublicKey: grant.hubPublicKey };
    ok(await hosted('bind', bound));
    const profile = { local: 'Default', profile: 'profile1', name: 'Default' };
    ok(await hosted('setup', profile));
    ok(await hosted('confirmKit', profile));
  } else {
    ok(await hub('confirmKit'));
    ok(await hub('command', command('profile', { op: 'node.create', id: 'profile1', type: 'profile', parent: 'root', pos: 'a', meta: { name: 'Default' } })));
    vault = ok(await hub('status')).vault;
  }

  async function moved() {
    let answer;
    for (let i = 0; i < 200; i++) {
      answer = ok(await move('step'));
      if (answer.state === 'done') return;
      if (['cancelled', 'failed'].includes(answer.state)) break;
      if (answer.state === 'kit' && answer.kit) ok(await move('kitSaved'));
    }
    assert.fail(`The move did not end: ${JSON.stringify(answer)}\n${log.slice(-10).join('\n')}`);
  }
  let port;
  const control = {
    '/test/hub': async () => bound,
    '/test/approve': async input => {
      const approval = await hosted('approve', input);
      membership = approval.membership ?? [];
      return approval;
    },
    '/test/pairing/code': async () => ok(await hub('pairingCode', { routes: [{ k: 'ip', host: '127.0.0.1', port }] })),
    '/test/pairing/approve': async () => ok(await hub('approve', { pairingId: pairing })),
    '/test/pin': async ({ id }) => {
      if (atHome) return ok(await hub('command', pin(id)));
      ok(await call('command', pin(id)));
      return ok(await on('sync'));
    },
    '/test/pins': async () => {
      if (!atHome) ok(await on('pull'));
      const tree = ok(atHome ? await hub('tree') : await call('tree'));
      return { ids: tree.state.nodes.map(node => node.id) };
    },
    '/test/plan': async ({ active }) => {
      entitlement = { ...entitlement, revision: entitlement.revision + 1, state: active ? 'active' : 'lapsed',
        paidThrough: active ? Date.now() + 3600000 : Date.now() - 1000 };
      return cloud.rpc('updateEntitlement', { accountId, vault, entitlement });
    },
    '/test/retire': () => cloud.rpc('retire', { accountId, vault, reason: 'purge' }),
    // The computer takes the library home. A vault born at Crescent Cloud gets a new Recovery Kit on the way, after the phone joined: the chain the
    // phone knows is then too short for the receipt.
    '/test/move/home': async () => {
      if (bornAt === 'cloud') {
        const kit = membership.find(record => record.type === 'member.add' && record.role === 'recovery').device;
        ok(await on('revoke', { device: kit }));
        ok(await on('sync'));
      } else {
        ok(await move('clear'));
      }
      ok(await move('start', { direction: 'home' }));
      await moved();
      ok(await on('openHome'));
      ok(await hub('sync'));
      atHome = true;
      return { ok: true };
    },
    '/test/move/cloud': async () => {
      ok(await move('start', { direction: 'upload' }));
      await moved();
      ok(await on('reopen'));
      for (let i = 0; i < 4; i++) await on('sync');
      atHome = false;
      return { ok: true };
    },
    '/test/handover': async () => accounts.handover(0).body,
  };

  // What the phone asked of the service, and of the computer.
  const seen = [], toComputer = [];
  const server = createServer(async (request, response) => {
    try {
      const sent = await body(request);
      if (control[request.url]) {
        const result = await control[request.url](sent.length ? JSON.parse(sent) : {});
        return response.writeHead(200, { 'Content-Type': 'application/json' }).end(JSON.stringify(result));
      }
      if (!request.url.startsWith('/v2/vaults/')) {
        toComputer.push({ method: request.method, url: request.url, headers: request.headers });
        // (the computer's person approves the request the phone then asks about)
        if (request.url.startsWith('/v2/pair/status?')) pairing = new URL(request.url, 'http://computer').searchParams.get('id');
        const answer = await on('wire', { method: request.method, target: request.url, headers: crescentHeaders(request.headers), body: sent.toString() });
        if (!answer.status) return response.destroy();          // no Hub is open: nothing listens
        return response.writeHead(answer.status, answer.headers).end(answer.body);
      }
      seen.push({ method: request.method, url: request.url, headers: request.headers });
      const answer = await cloud.mf.dispatchFetch(origin + request.url, { method: request.method, headers: crescentHeaders(request.headers),
        ...(sent.length ? { body: sent } : {}) });
      const signature = answer.headers.get('Crescent-Hub-Signature');
      response.writeHead(answer.status, { 'Content-Type': answer.headers.get('Content-Type') ?? 'application/json',
        ...(signature ? { 'Crescent-Hub-Signature': signature } : {}) });
      response.end(Buffer.from(await answer.arrayBuffer()));
    } catch (error) {
      console.error(error);
      response.writeHead(500).end();
    }
  });
  const sockets = new WebSocketServer({ noServer: true });
  const signatures = new WeakMap();
  sockets.on('headers', (headers, request) => headers.push('Crescent-Hub-Signature: ' + signatures.get(request)));
  server.on('upgrade', async (request, socket, head) => {
    seen.push({ method: request.method, url: request.url, headers: request.headers });
    const upstream = await cloud.mf.dispatchFetch(origin + request.url, { headers: { ...crescentHeaders(request.headers), Upgrade: 'websocket' } });
    if (upstream.status !== 101) return socket.end(`HTTP/1.1 ${upstream.status} Refused\r\n\r\n`);
    signatures.set(request, upstream.headers.get('Crescent-Hub-Signature'));
    sockets.handleUpgrade(request, socket, head, phone => {
      upstream.webSocket.addEventListener('message', event => phone.send(event.data));
      upstream.webSocket.accept();
      phone.on('close', () => upstream.webSocket.close());
    });
  });
  await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
  port = server.address().port;
  t.after(async () => {
    child.kill();
    for (const phone of sockets.clients) phone.terminate();
    server.closeAllConnections();
    server.close();
    await cloud.mf.dispose();
  });

  // One test of HostedWorkerTests, which must have run and passed.
  async function phoneTest(name) {
    const root = fileURLToPath(new URL('../../..', import.meta.url));
    const scratch = process.env.CRESCENT_SWIFT_SCRATCH;
    const swift = spawn('swift', ['test', '--package-path', 'ios/Packages/CrescentCore', '--filter', `HostedWorkerTests/${name}$`,
      ...(scratch ? ['--scratch-path', scratch] : [])],
      { cwd: root, env: { ...process.env, CRESCENT_PHONE_INTEROP: `http://127.0.0.1:${server.address().port}` } });
    let output = '';
    for (const stream of [swift.stdout, swift.stderr]) stream.on('data', data => { output += data; });
    const status = await new Promise(resolve => swift.on('close', resolve));
    assert.equal(status, 0, output.slice(-6000));
    assert.match(output, /Executed 1 test, with 0 failures/, output.slice(-3000));
    assert.doesNotMatch(output, /test skipped/, 'The phone test must have run');
  }
  // What goes to the service is addressed to this vault, and nothing carries an account's session.
  function onlySigned() {
    for (const request of seen) assert.match(request.url, new RegExp(`^/v2/vaults/${vault}/v2/`), request.url);
    for (const request of [...seen, ...toComputer]) {
      assert.equal(request.headers.authorization, undefined, request.url);
      assert.equal(request.headers.cookie, undefined, request.url);
    }
  }
  return { seen, toComputer, accounts, phoneTest, onlySigned };
}

const skip = binary ? false : 'CRESCENT_HOSTED_REPLICA is not set';
const routes = requests => [...new Set(requests.map(r => r.method + ' ' + r.url.split('/v2/').pop().split('?')[0]))].join(', ');

test('the phone joins a vault on Crescent Cloud, syncs with its computer, waits out a lapse and keeps its changes when the vault is retired',
  { skip, timeout: 600000 }, async t => {
    const { seen, toComputer, phoneTest, onlySigned } = await world(t, { bornAt: 'cloud' });
    await phoneTest('testThePhoneAgainstTheRealWorker');
    assert.ok(seen.length > 5, 'The phone reached the Worker');
    assert.equal(toComputer.length, 0, 'No computer is asked about a vault on Crescent Cloud');
    onlySigned();
    t.diagnostic(`${seen.length} requests from the phone: ${routes(seen)}`);
  });

test('the phone follows a library born on Crescent Cloud to a computer, and sends what waited once', { skip, timeout: 600000 }, async t => {
  const { seen, toComputer, accounts, phoneTest, onlySigned } = await world(t, { bornAt: 'cloud' });
  await phoneTest('testThePhoneFollowsALibraryFromCrescentCloudToAComputer');
  assert.equal(accounts.published.length, 1);
  assert.ok(toComputer.some(request => request.url === '/v2/handover'), 'The longer chain came from the computer');
  onlySigned();
  t.diagnostic(`${seen.length} requests to the Worker (${routes(seen)}); ${toComputer.length} to the computer (${routes(toComputer)})`);
});

test('a phone paired with a computer follows its library to Crescent Cloud and home again', { skip, timeout: 600000 }, async t => {
  const { seen, toComputer, accounts, phoneTest, onlySigned } = await world(t, { bornAt: 'computer' });
  await phoneTest('testAPairedPhoneFollowsItsLibraryToCrescentCloudAndHome');
  assert.equal(accounts.published.length, 2, 'The library moved twice');
  onlySigned();
  t.diagnostic(`${seen.length} requests to the Worker (${routes(seen)}); ${toComputer.length} to the computer (${routes(toComputer)})`);
});
