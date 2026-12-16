// Copyright 2026 Crescent Authors. MIT License.
// The native hosted desktop replica (native/core/sync) against this Worker under local workerd. Not part of `npm test`: it needs the driver built by CMake.
//   cmake -S native/core/sync -B build/sync && cmake --build build/sync --target crescent_hosted_replica
//   CRESCENT_HOSTED_REPLICA=$PWD/build/sync/crescent_hosted_replica node --test packages/cloud/worker/native-interop.test.mjs
// The accounts service is played by this file: it provisions the vault and carries an approval, which is all it does between the two. No hosted resource is used.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import test from 'node:test';
import { fileURLToPath } from 'node:url';
import { build } from 'esbuild';
import { Miniflare } from 'miniflare';

const binary = process.env.CRESCENT_HOSTED_REPLICA;
const origin = 'https://sync.crescentbrowser.com';
const accountId = 'account-interop';
const later = () => Date.now() + 3600000;

async function service() {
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
        const call = new URL(request.url).pathname === '/provision' ? 'provision' : 'updateEntitlement';
        return Response.json(await env.SYNC[call](input));
      } };`,
    }],
  });
  await mf.ready;
  const accounts = await mf.getWorker('accounts');
  const rpc = async (path, input) => (await accounts.fetch('https://accounts.test' + path, { method: 'POST', body: JSON.stringify(input) })).json();
  return { mf, rpc };
}

// The driver process. `run` sends one command and serves the requests its replica makes until the result line.
function driver(mf) {
  const child = spawn(binary, [], { stdio: ['pipe', 'pipe', 'inherit'] });
  const lines = createInterface({ input: child.stdout })[Symbol.asyncIterator]();
  const state = { offline: false, requests: [] };
  const write = value => child.stdin.write(JSON.stringify(value) + '\n');
  async function run(command) {
    write(command);
    for (;;) {
      const { value, done } = await lines.next();
      assert.ok(!done, 'The native driver stopped');
      const line = JSON.parse(value);
      if ('result' in line) return line.result;
      const { method, target, headers, body } = line.http;
      if (state.offline) {
        write({ status: 0, body: '' });
        continue;
      }
      // What the browser's transport sends: the Crescent headers and, with a body, its type (sync_replica_service.cc).
      const sent = Object.fromEntries(Object.entries(headers).filter(([name]) => name.toLowerCase().startsWith('crescent-')));
      if (body) sent['Content-Type'] = 'application/json';
      const response = await mf.dispatchFetch(origin + target, { method, headers: sent, ...(body ? { body } : {}) });
      const text = await response.text();
      state.requests.push({ client: command.client, method, path: target.replace(/^\/v2\/vaults\/[^/]+/, ''), status: response.status, answer: text.slice(0, 200) });
      write({ status: response.status, body: text, signature: response.headers.get('Crescent-Hub-Signature') ?? '' });
    }
  }
  return { child, run, state };
}

test('the native hosted replica sets up a vault, takes a second computer and keeps unsent edits through a lapse', { skip: binary ? false : 'CRESCENT_HOSTED_REPLICA is not set' }, async t => {
  const cloud = await service();
  const native = driver(cloud.mf);
  t.after(async () => {
    native.child.kill();
    await cloud.mf.dispose();
  });
  const { run, state } = native;
  const hosted = (client, action, args = {}) => run({ client, do: 'hosted', action, args });
  const call = (client, action, args = {}) => run({ client, do: 'call', action, args: JSON.stringify(args) });
  const status = client => run({ client, do: 'status' });
  const ok = (result, label) => {
    assert.equal(result.ok, true, `${label}: ${JSON.stringify(result)}\n${JSON.stringify(state.requests.slice(-4), null, 1)}`);
    return result;
  };
  const complete = (result, label) => {
    ok(result, label);
    assert.equal(result.complete, true, `${label}: ${JSON.stringify(result)}\n${JSON.stringify(state.requests.slice(-4), null, 1)}`);
    return result;
  };

  // The founder: identity, the signed founding record the accounts service checks, its grant, the vault, the Recovery Kit and the first Profile.
  const identity = ok(await hosted('founder', 'prepare', { founder: true }), 'prepare');
  assert.equal(identity.founder, true);
  const claim = ok(await hosted('founder', 'proof', { account: accountId, installation: 'installation-hash' }), 'proof');
  if (process.env.CRESCENT_ACCOUNTS_PROOF) {
    // The accounts service's own check of a founding claim, when its source is at hand (it is not in this repository).
    const { verifiesFounder } = await import(process.env.CRESCENT_ACCOUNTS_PROOF);
    assert.ok(verifiesFounder(claim.record, claim.proof, accountId, 'installation-hash'), 'The accounts service would refuse the founding claim');
  }
  const entitlement = { revision: 1, plan: 'cloud', interval: 'month', state: 'active', paidThrough: later() };
  const grant = await cloud.rpc('/provision', { accountId, vault: identity.vault, founder: identity.device, entitlement });
  assert.equal(grant.ok, true, JSON.stringify(grant));
  const bound = { vault: grant.vault, hubPublicKey: grant.hubPublicKey };
  ok(await hosted('founder', 'bind', bound), 'bind');
  const profile = { local: 'Default', profile: 'profile1', name: 'Default' };
  const pending = ok(await hosted('founder', 'setup', profile), 'setup');
  assert.match(pending.kit.code, /\S/);
  assert.equal(ok(await hosted('founder', 'setup', profile), 'setup again').kit.code, pending.kit.code);
  ok(await hosted('founder', 'confirmKit', profile), 'confirmKit');
  assert.equal((await status('founder')).hostedRecoverySaved, true);

  // A second computer joins only with a member's approval.
  const second = ok(await hosted('second', 'prepare'), 'second prepare');
  ok(await hosted('second', 'bind', bound), 'second bind');
  assert.equal((await run({ client: 'second', do: 'pull' })).ok, false, 'An unapproved computer must not read the vault');
  const approval = ok(await hosted('founder', 'approve', second), 'approve');
  assert.ok(approval.record && Array.isArray(approval.membership), JSON.stringify(Object.keys(approval)));
  assert.match(second.nonce, /^[0-9a-f]{32}$/);
  if (process.env.CRESCENT_ACCOUNTS_PROOF) {
    // What the accounts service checks of an enrollment request and of the answer it carries back.
    const { keyDevice, publicMembership } = await import(process.env.CRESCENT_ACCOUNTS_PROOF);
    assert.equal(keyDevice(second.publicKey), second.device);
    assert.ok(publicMembership(approval.record, identity.vault) &&
      approval.membership.every((record, index) => publicMembership(record, identity.vault) && record.index === index + 1) &&
      approval.membership.some(record => record.signature === approval.record.signature && record.index === approval.record.index),
      'The accounts service would refuse the approval');
  }
  complete(await hosted('second', 'accept', { state: 'ready', expiresAt: Date.now() + 600000, record: approval.record, membership: approval.membership }), 'accept');
  ok(await run({ client: 'second', do: 'link', local: 'Default', profile: 'profile1' }), 'link');

  // Edits both ways, with the founder told over its socket.
  const watch = ok(await run({ client: 'founder', do: 'watch' }), 'watch');
  const upgrade = await cloud.mf.dispatchFetch(origin + watch.target, { headers: { ...watch.headers, Upgrade: 'websocket' } });
  assert.equal(upgrade.status, 101);
  ok(await run({ client: 'founder', do: 'upgrade', signature: upgrade.headers.get('Crescent-Hub-Signature') }), 'the signed upgrade');
  const messages = [];
  upgrade.webSocket.addEventListener('message', event => messages.push(event.data));
  upgrade.webSocket.accept();
  const pin = (id, url) => ({ command: { id: 'command-' + id, actor: { type: 'user' }, ops: [{ op: 'node.create', id, type: 'pin', parent: 'fav:profile1',
    pos: id === 'pinsecond' ? 'm' : id === 'pinfounder' ? 't' : 'w', content: { url, title: id } }] } });
  ok(await call('second', 'command', pin('pinsecond', 'https://example.com/second')), 'second command');
  complete(await run({ client: 'second', do: 'sync' }), 'second sync');
  assert.equal((await status('second')).pending, 0);
  for (let i = 0; i < 40 && !messages.length; i++) await new Promise(resolve => setTimeout(resolve, 50));
  assert.deepEqual(messages.slice(0, 1), ['changed']);
  upgrade.webSocket.close();
  complete(await run({ client: 'founder', do: 'pull' }), 'founder pull');
  assert.ok((await call('founder', 'tree')).state.nodes.some(node => node.id === 'pinsecond'));
  ok(await call('founder', 'command', pin('pinfounder', 'https://example.com/founder')), 'founder command');
  complete(await run({ client: 'founder', do: 'sync' }), 'founder sync');
  complete(await run({ client: 'second', do: 'pull' }), 'second pull');
  assert.ok((await call('second', 'tree')).state.nodes.some(node => node.id === 'pinfounder'));

  // A further Profile of the second computer.
  ok(await hosted('second', 'addProfile', { local: 'Profile 2', profile: 'profile2', name: 'Work' }), 'addProfile');

  // Cloud covers two devices: a third is refused with the service's own code, and the next approval is not stuck behind it.
  const third = ok(await hosted('third', 'prepare'), 'third prepare');
  const refused = await hosted('founder', 'approve', third);
  assert.equal(refused.error, 'DEVICE_LIMIT', JSON.stringify(refused));

  // The plan lapses: the edit waits, the reason is said, and it goes once the plan is active again.
  assert.equal((await cloud.rpc('/update', { accountId, vault: grant.vault,
    entitlement: { ...entitlement, revision: 2, state: 'lapsed', paidThrough: Date.now() - 1000 } })).ok, true);
  ok(await call('second', 'command', pin('pinlapsed', 'https://example.com/lapsed')), 'command while lapsed');
  const held = await run({ client: 'second', do: 'sync' });
  assert.notEqual(held.complete, true, JSON.stringify(held));
  const lapsed = await status('second');
  assert.equal(lapsed.pending, 1);
  assert.equal(lapsed.stopped, 'ENTITLEMENT_INACTIVE', JSON.stringify(state.requests.slice(-3)));
  assert.equal((await run({ client: 'second', do: 'reopen' })).ok, true);
  assert.equal((await status('second')).pending, 1, 'The unsent edit survives a restart');
  assert.equal((await cloud.rpc('/update', { accountId, vault: grant.vault,
    entitlement: { ...entitlement, revision: 3, paidThrough: later() } })).ok, true);
  complete(await run({ client: 'second', do: 'sync' }), 'sync after renewing');
  assert.equal((await status('second')).pending, 0);

  // Offline keeps the edit; a restart keeps the pin and the pairing.
  state.offline = true;
  ok(await call('founder', 'command', pin('pinoffline', 'https://example.com/offline')), 'offline command');
  assert.notEqual((await run({ client: 'founder', do: 'sync' })).complete, true);
  assert.equal((await status('founder')).pending, 1);
  state.offline = false;
  complete(await run({ client: 'founder', do: 'sync' }), 'sync after offline');
});
