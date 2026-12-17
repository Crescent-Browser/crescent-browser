// Copyright 2026 Crescent Authors. MIT License.
// The phone's client (ios/Packages/CrescentCore) against this Worker under local workerd, with the native hosted desktop replica as the computer that sets
// up the vault and approves the phone. Not part of `npm test`: it needs that driver built by CMake, and macOS with Swift.
//   cmake -S native/core/sync -B build/sync -G Ninja && cmake --build build/sync --target crescent_hosted_replica
//   CRESCENT_HOSTED_REPLICA=$PWD/build/sync/crescent_hosted_replica node --test packages/cloud/worker/phone-interop.test.mjs
// CRESCENT_SWIFT_SCRATCH, when set, is where Swift builds. This file plays the accounts service (it provisions the vault and carries the approval) and puts
// the Worker on a local port for the phone, which runs as HostedWorkerTests. No hosted resource is used.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { createServer } from 'node:http';
import { createInterface } from 'node:readline';
import test from 'node:test';
import { fileURLToPath } from 'node:url';
import { build } from 'esbuild';
import { Miniflare } from 'miniflare';
import { WebSocketServer } from 'ws';          // (Miniflare's own dependency)

const binary = process.env.CRESCENT_HOSTED_REPLICA;
const origin = 'https://sync.crescentbrowser.com';
const accountId = 'account-phone-interop';
const later = () => Date.now() + 3600000;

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

// The computer. `run` sends the driver one command, serves the requests its replica makes, and resolves with the result; one command at a time.
function computer(mf) {
  const child = spawn(binary, [], { stdio: ['pipe', 'pipe', 'inherit'] });
  const lines = createInterface({ input: child.stdout })[Symbol.asyncIterator]();
  let last = Promise.resolve();
  async function serve(command) {
    child.stdin.write(JSON.stringify(command) + '\n');
    for (;;) {
      const { value, done } = await lines.next();
      assert.ok(!done, 'The native driver stopped');
      const line = JSON.parse(value);
      if ('result' in line) return line.result;
      const { method, target, headers, body } = line.http;
      const sent = Object.fromEntries(Object.entries(headers).filter(([name]) => name.toLowerCase().startsWith('crescent-')));
      if (body) sent['Content-Type'] = 'application/json';
      const response = await mf.dispatchFetch(origin + target, { method, headers: sent, ...(body ? { body } : {}) });
      child.stdin.write(JSON.stringify({ status: response.status, body: await response.text(),
        signature: response.headers.get('Crescent-Hub-Signature') ?? '' }) + '\n');
    }
  }
  const run = command => (last = last.catch(() => {}).then(() => serve(command)));
  return { child, run };
}

const crescentHeaders = headers => Object.fromEntries(Object.entries(headers)
  .filter(([name]) => name.startsWith('crescent-') || name === 'content-type'));
const body = async request => {
  const chunks = [];
  for await (const chunk of request) chunks.push(chunk);
  return Buffer.concat(chunks);
};

test('the phone joins a vault on Crescent Cloud, syncs with its computer, waits out a lapse and keeps its changes when the vault is retired',
  { skip: binary ? false : 'CRESCENT_HOSTED_REPLICA is not set', timeout: 600000 }, async t => {
    const cloud = await worker();
    const { child, run } = computer(cloud.mf);
    const ok = result => { assert.equal(result.ok, true, JSON.stringify(result)); return result; };
    const hosted = (client, action, args = {}) => run({ client, do: 'hosted', action, args });
    const call = (action, args = {}) => run({ client: 'founder', do: 'call', action, args: JSON.stringify(args) });

    const identity = ok(await hosted('founder', 'prepare', { founder: true }));
    ok(await hosted('founder', 'proof', { account: accountId, installation: 'installation-hash' }));
    let entitlement = { revision: 1, plan: 'cloud', interval: 'month', state: 'active', paidThrough: later() };
    const grant = await cloud.rpc('provision', { accountId, vault: identity.vault, founder: identity.device, entitlement });
    assert.equal(grant.ok, true, JSON.stringify(grant));
    const bound = { vault: grant.vault, hubPublicKey: grant.hubPublicKey };
    ok(await hosted('founder', 'bind', bound));
    const profile = { local: 'Default', profile: 'profile1', name: 'Default' };
    ok(await hosted('founder', 'setup', profile));
    ok(await hosted('founder', 'confirmKit', profile));

    // What the test on the phone's side asks of the computer and of the accounts service.
    const control = {
      '/test/hub': async () => bound,
      '/test/approve': input => hosted('founder', 'approve', input),
      '/test/pin': async ({ id }) => {
        ok(await call('command', { command: { id: 'command-' + id, actor: { type: 'user' }, ops: [{ op: 'node.create', id, type: 'pin',
          parent: 'fav:profile1', pos: 't', content: { url: 'https://example.com/' + id, title: id } }] } }));
        return ok(await run({ client: 'founder', do: 'sync' }));
      },
      '/test/pins': async () => {
        ok(await run({ client: 'founder', do: 'pull' }));
        return { ids: (await call('tree')).state.nodes.map(node => node.id) };
      },
      '/test/plan': async ({ active }) => {
        entitlement = { ...entitlement, revision: entitlement.revision + 1, state: active ? 'active' : 'lapsed',
          paidThrough: active ? later() : Date.now() - 1000 };
        return cloud.rpc('updateEntitlement', { accountId, vault: grant.vault, entitlement });
      },
      '/test/retire': () => cloud.rpc('retire', { accountId, vault: grant.vault, reason: 'purge' }),
    };
    const seen = [];
    const server = createServer(async (request, response) => {
      try {
        const sent = await body(request);
        if (control[request.url]) {
          const result = await control[request.url](sent.length ? JSON.parse(sent) : {});
          return response.writeHead(200, { 'Content-Type': 'application/json' }).end(JSON.stringify(result));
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
    t.after(async () => {
      child.kill();
      for (const phone of sockets.clients) phone.terminate();
      server.closeAllConnections();
      server.close();
      await cloud.mf.dispose();
    });

    const root = fileURLToPath(new URL('../../..', import.meta.url));
    const scratch = process.env.CRESCENT_SWIFT_SCRATCH;
    const swift = spawn('swift', ['test', '--package-path', 'ios/Packages/CrescentCore', '--filter', 'HostedWorkerTests',
      ...(scratch ? ['--scratch-path', scratch] : [])],
      { cwd: root, env: { ...process.env, CRESCENT_PHONE_INTEROP: `http://127.0.0.1:${server.address().port}` } });
    let output = '';
    for (const stream of [swift.stdout, swift.stderr]) stream.on('data', data => { output += data; });
    const status = await new Promise(resolve => swift.on('close', resolve));
    assert.equal(status, 0, output.slice(-6000));
    assert.match(output, /Executed 1 test, with 0 failures/, output.slice(-3000));
    assert.doesNotMatch(output, /test skipped/, 'The phone test must have run');

    assert.ok(seen.length > 5, 'The phone reached the Worker');
    for (const request of seen) {
      assert.match(request.url, new RegExp(`^/v2/vaults/${grant.vault}/v2/`), request.url);
      assert.equal(request.headers.authorization, undefined, request.url);
      assert.equal(request.headers.cookie, undefined, request.url);
    }
    t.diagnostic(`${seen.length} requests from the phone: ${[...new Set(seen.map(r => r.method + ' ' + r.url.split('/v2/').pop().split('?')[0]))].join(', ')}`);
  });
