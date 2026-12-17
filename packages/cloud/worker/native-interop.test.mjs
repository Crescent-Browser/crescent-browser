// Copyright 2026 Crescent Authors. MIT License.
// The native hosted desktop replica (native/core/sync) against this Worker under local workerd. Not part of `npm test`: it needs the driver built by CMake.
//   cmake -S native/core/sync -B build/sync && cmake --build build/sync --target crescent_hosted_replica
//   CRESCENT_HOSTED_REPLICA=$PWD/build/sync/crescent_hosted_replica node --test packages/cloud/worker/native-interop.test.mjs
// The accounts service is played by this file: it provisions the vault, carries an approval, and books, stops and publishes the moves of the whole Hub through the
// Worker's service binding. No hosted resource is used.
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { randomUUID } from 'node:crypto';
import { createInterface } from 'node:readline';
import test from 'node:test';
import { fileURLToPath } from 'node:url';
import { build } from 'esbuild';
import { Miniflare } from 'miniflare';
import { unb64 } from '../../protocol/src/b64.mjs';
import { encodeBytes } from '../../protocol/src/cjson.mjs';
import { verify } from '../../protocol/src/crypto.mjs';

const binary = process.env.CRESCENT_HOSTED_REPLICA;
const origin = 'https://sync.crescentbrowser.com';
const accountId = 'account-interop';
const later = () => Date.now() + 3600000;
const HOUR = 3600000, DAY = 24 * HOUR;

// The Worker with a clock that can be moved on, for what takes it days (the sweep): `/__advance?ms=`. The test moves the computers' clocks by as much (the driver's "advance").
const movableClock = `
import worker from './index.mjs';
export * from './index.mjs';
const real = Date.now.bind(Date);
let ahead = 0;
Date.now = () => real() + ahead;
export default { ...worker, fetch(request, env, context) {
  const url = new URL(request.url);
  if (url.pathname !== '/__advance') return worker.fetch(request, env, context);
  ahead += Number(url.searchParams.get('ms'));
  return new Response('ok');
} };
`;

async function service() {
  const script = await build({ stdin: { contents: movableClock, resolveDir: fileURLToPath(new URL('.', import.meta.url)) }, bundle: true, format: 'esm',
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
        const name = new URL(request.url).pathname.slice(1);
        return Response.json(await env.SYNC[name === 'update' ? 'updateEntitlement' : name](input));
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
  // `drop`: the answer to the next request on this path is lost after the service acted on it. `unheard`: the next accounts request of this action never arrives.
  const state = { offline: false, requests: [], drop: null, unheard: null, accounts: null };
  const write = value => child.stdin.write(JSON.stringify(value) + '\n');
  async function run(command) {
    write(command);
    for (;;) {
      const { value, done } = await lines.next();
      assert.ok(!done, 'The native driver stopped');
      const line = JSON.parse(value);
      if ('result' in line) return line.result;
      if ('accounts' in line) {
        const unheard = state.unheard === line.accounts.action;
        if (unheard) state.unheard = null;
        write(state.offline || unheard ? { status: 0 } : await state.accounts.ask(line.accounts));
        continue;
      }
      if ('lookup' in line) {
        write(state.offline ? { status: 0 } : state.accounts.lookup());
        continue;
      }
      if ('handover' in line) {
        write(state.offline ? { status: 0 } : state.accounts.handover(line.handover));
        continue;
      }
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
      const path = target.replace(/^\/v2\/vaults\/[^/]+/, '');
      state.requests.push({ client: command.client, method, path, status: response.status, answer: text.slice(0, 200) });
      if (state.drop === path) {
        state.drop = null;
        write({ status: 0, body: '' });
        continue;
      }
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

// ---- moves of the whole Hub ----
const installation = randomUUID();
const paid = () => ({ revision: 1, plan: 'cloud', interval: 'month', state: 'active', paidThrough: later() });

// The accounts service's POST /api/hosted-hub/move, on the Worker's binding: it books a move, stops it, and publishes its receipt. `lookup` is the part of
// POST /api/hub-setup that says where the account is placed, which every booking and every cancel has to name.
function accountsService(cloud) {
  const moves = new Map();    // move id -> {vault, direction, relationship, sequence}
  const founders = new Map(); // vault -> the device that founded it
  const published = [];
  const relationship = randomUUID();
  let unbooked = 0;           // moves cancelled before they were booked: each advances the placement
  const sequence = () => published.length + unbooked;
  const lookup = () => ({ status: 200, body: { role: 'host', hosting: 'local', relationship, ready: true, initialized: true, canRelease: false,
    moveSeq: sequence(), move: null } });
  // That the account founded a vault it has not hosted: the founder's claim. For a Hub that took over from another computer the Worker's own check of its chain and moves.
  const founded = async ({ vault, sourcePublicKey, record, membership, moves, proof }) => {
    if (record?.type !== 'vault.create' || record.vault !== vault || typeof proof !== 'string') return null;
    if (moves) {
      const claim = await cloud.rpc('/verifyPlacementClaim', { accountId, vault, installation, sourcePublicKey, record, membership, moves, proof,
        lastMoveId: moves.at(-1)?.moveId });
      return claim.ok ? claim.founder : null;
    }
    const claim = Buffer.concat([Buffer.from('crescent/v2/hosted-claim\0'), encodeBytes({ account: accountId, installation, vault })]);
    return record.publicKey === sourcePublicKey && verify(unb64(sourcePublicKey), claim, unb64(proof)) ? record.device : null;
  };
  // GET /api/hosted-hub/handover?after=<index>: the published receipts, eight to a page.
  const handover = after => {
    if (!published.length) return answer(404, { error: 'not_found' });
    const later = published.filter(receipt => receipt.payload.index > after);
    return answer(200, { hosting: 'cloud', relationship, moves: later.slice(0, 8), more: later.length > 8 });
  };
  const names = request => typeof request.relationship === 'string' && Number.isSafeInteger(request.sequence) && request.sequence >= 0;
  // The Worker's own check that a member of the vault asks to take it.
  const member = async ({ vault, moveId, sourcePublicKey, destinationPublicKey, device, memberProof }) =>
    (await cloud.rpc('/verifyMoveMember', { accountId, vault, moveId, installation, sourcePublicKey, destinationPublicKey, device, proof: memberProof })).ok;
  const answer = (status, body) => ({ status, body });
  const outcomeOf = async (move, moveId) => (await cloud.rpc('/outcome', { accountId, vault: move.vault, moveId })).outcome;
  async function ask(request) {
    const { action, moveId } = request;
    if (action === 'prepare') {
      const { vault, direction, device, sourcePublicKey, destinationPublicKey } = request;
      const home = direction === 'to-personal';
      if (!names(request)) return answer(400, { error: 'invalid_move' });
      const kept = moves.get(moveId) ?? { relationship, sequence: sequence() };
      if (kept.relationship !== request.relationship || kept.sequence !== request.sequence) return answer(409, { error: 'move_conflict' });
      if (!home && !founders.has(vault)) {
        const founder = await founded(request);
        if (!founder) return answer(403, { error: 'founder_proof_required' });
        founders.set(vault, founder);
      }
      if (home && !await member(request)) return answer(403, { error: 'member_proof_required' });
      const booked = await cloud.rpc('/prepareTransfer', { accountId, vault, founder: founders.get(vault), moveId, sourcePublicKey, direction,
        ...(home ? { destinationPublicKey, member: device } : { entitlement: paid() }) });
      if (!booked.ok) return answer(409, { error: booked.error === 'MOVE_CANCELLED' ? 'move_cancelled' : 'move_retry', sync: booked.error });
      moves.set(moveId, { vault, direction, relationship: request.relationship, sequence: request.sequence });
      return answer(200, { phase: 'prepared', hubPublicKey: booked.hubPublicKey });
    }
    let move = moves.get(moveId);
    if (action === 'cancel') {
      if (!move) {
        const { direction } = request;
        if (!direction || !names(request) || request.relationship !== relationship || request.sequence !== sequence()) return answer(409, { error: 'move_conflict' });
        if (direction === 'to-personal') {
          if (!['vault', 'device', 'sourcePublicKey', 'destinationPublicKey'].every(field => typeof request[field] === 'string'))
            return answer(409, { error: 'move_conflict' });
          if (!await member(request)) return answer(403, { error: 'member_proof_required' });
        }
        move = { vault: request.vault, direction, relationship, sequence: request.sequence };
        moves.set(moveId, move);
        unbooked++;
      }
      const stopped = await cloud.rpc('/stop', { accountId, vault: move.vault, moveId, direction: move.direction, reason: request.reason });
      if (!stopped.ok) return answer(409, { error: 'move_retry', sync: stopped.error });
      return stopped.outcome.result === 'committed' ? answer(409, { error: 'move_finished' }) : answer(200, { phase: 'cancelled' });
    }
    if (!move) return answer(409, { error: 'move_conflict' });
    const outcome = await outcomeOf(move, moveId);
    if (action === 'progress') return outcome?.result === 'open' ? answer(200, { phase: 'prepared' }) : answer(409, { error: 'move_conflict' });
    if (outcome?.result !== 'committed') return answer(409, { error: 'receipt_unconfirmed' });
    if (outcome.receipt) {
      published.push(outcome.receipt);
      assert.equal((await cloud.rpc('/ack', { accountId, vault: move.vault, moveId })).ok, true);
    }
    return answer(200, { phase: 'committed' });
  }
  return { ask, lookup, handover, published, founders, unbooked: () => unbooked };
}

async function computers(t) {
  const cloud = await service();
  const native = driver(cloud.mf);
  t.after(async () => {
    native.child.kill();
    await cloud.mf.dispose();
  });
  const { run, state } = native;
  state.accounts = accountsService(cloud);
  const tail = () => JSON.stringify(state.requests.slice(-6), null, 1);
  const ok = (result, label) => {
    assert.equal(result.ok, true, `${label}: ${JSON.stringify(result)}\n${tail()}`);
    return result;
  };
  const hosted = async (client, action, args = {}) => ok(await run({ client, do: 'hosted', action, args }), `${client} ${action}`);
  const call = (client, action, args = {}) => run({ client, do: 'call', action, args: JSON.stringify(args) });
  const status = client => run({ client, do: 'status' });
  const sync = client => run({ client, do: 'sync' });
  const synced = async (client, label) => {
    const result = ok(await sync(client), label);
    assert.equal(result.complete, true, `${label}: ${JSON.stringify(result)}\n${tail()}`);
    assert.equal((await status(client)).pending, 0, label);
  };
  const move = (client, action, more = {}) => run({ client, do: 'move', action, account: accountId, installation, ...more });
  const hub = async (client, action, args = {}) => ok(await run({ client, do: 'hub', action, args }), `${client} hub ${action}`);
  // Steps the driver until the move is over, or until `until` says so.
  async function steps(client, until = () => false) {
    const seen = [];
    let answer;
    for (let i = 0; i < 200; i++) {
      answer = ok(await move(client, 'step'), 'step');
      if (seen.at(-1) !== answer.state) seen.push(answer.state);
      if (['done', 'cancelled', 'failed'].includes(answer.state) || until(answer)) return { answer, seen };
      if (answer.state === 'kit' && answer.kit) ok(await move(client, 'kitSaved'), 'kit saved');
    }
    assert.fail(`The move did not end: ${JSON.stringify(answer)} ${seen}\n${tail()}`);
  }
  const pin = (id, parent) => ({ command: { id: 'command-' + id, actor: { type: 'user' }, ops: [{ op: 'node.create', id, type: 'pin', parent,
    pos: 'n', content: { url: 'https://example.com/' + id, title: id } }] } });
  const holds = (view, ...ids) => {
    const text = JSON.stringify(view);
    for (const id of ids) assert.ok(text.includes(`"${id}"`), `${id} is lost: ${text.slice(0, 400)}`);
  };

  // A vault made at Crescent Cloud on `founder`, with a second computer, a pin and a saved page.
  async function born() {
    const identity = await hosted('founder', 'prepare', { founder: true });
    await hosted('founder', 'proof', { account: accountId, installation: 'installation-hash' });
    const grant = await cloud.rpc('/provision', { accountId, vault: identity.vault, founder: identity.device, entitlement: paid() });
    assert.equal(grant.ok, true, JSON.stringify(grant));
    state.accounts.founders.set(grant.vault, identity.device);
    const bound = { vault: grant.vault, hubPublicKey: grant.hubPublicKey };
    await hosted('founder', 'bind', bound);
    const profile = { local: 'Default', profile: 'profile1', name: 'Default' };
    await hosted('founder', 'setup', profile);
    await hosted('founder', 'confirmKit', profile);
    const second = await hosted('second', 'prepare');
    await hosted('second', 'bind', bound);
    const approval = await hosted('founder', 'approve', second);
    await hosted('second', 'accept', { state: 'ready', expiresAt: Date.now() + 600000, record: approval.record, membership: approval.membership });
    ok(await run({ client: 'second', do: 'link', local: 'Default', profile: 'profile1' }), 'link');
    ok(await call('founder', 'command', pin('pinfounder', 'fav:profile1')), 'a pin');
    await synced('founder', 'founder sync');
    ok(await run({ client: 'founder', do: 'putFile', text: 'a saved page' }), 'a saved page');
    await synced('second', 'second sync');
    const lapse = async () => assert.equal((await cloud.rpc('/update', { accountId, vault: grant.vault,
      entitlement: { ...paid(), revision: 2, state: 'lapsed', paidThrough: Date.now() - 1000 } })).ok, true);
    return { grant, membership: approval.membership, lapse };
  }
  async function cameHome(client, ...ids) {
    ok(await run({ client, do: 'openHome' }), 'the Hub opens');
    ok(await run({ client, do: 'hub', action: 'sync', args: {} }), 'what waited goes in');
    holds(await hub(client, 'tree'), ...ids);
    ok(await run({ client, do: 'hub', action: 'command', args: pin('pinafter', 'fav:profile1') }), 'it takes a write');
    const files = ok(await run({ client, do: 'files' }), 'files').files.map(file => file.text);
    assert.ok(files.includes('a saved page'), JSON.stringify(files));
  }
  return { cloud, run, state, ok, hosted, call, status, sync, synced, move, hub, steps, pin, holds, born, cameHome };
}

const skip = binary ? false : 'CRESCENT_HOSTED_REPLICA is not set';

test('a vault made at Crescent Cloud comes home, and the other computer follows it', { skip }, async t => {
  const c = await computers(t);
  const { membership } = await c.born();
  // What a follower that is behind asks the place the vault is at: its chain, in a signed request.
  const chain = c.ok(await c.run({ client: 'second', do: 'chain' }), 'chain');
  assert.deepEqual(chain.membership, membership);
  c.ok(await c.move('founder', 'start', { direction: 'home' }), 'start');
  const { answer } = await c.steps('founder');
  assert.equal(answer.state, 'done', JSON.stringify(answer));
  assert.equal(c.state.accounts.published.length, 1);

  // The retired service proves nothing to the follower: it waits, then follows the published receipt.
  c.ok(await c.call('second', 'command', c.pin('pinqueued', 'fav:profile1')), 'queued');
  assert.notEqual((await c.sync('second')).complete, true);
  const waiting = await c.status('second');
  assert.equal(waiting.pending, 1);
  assert.equal(waiting.stopped, undefined, JSON.stringify(waiting));
  await c.cameHome('founder', 'pinfounder');
  const followed = c.ok(await c.run({ client: 'second', do: 'follow', receipts: c.state.accounts.published, membership,
    host: '192.168.1.20', port: 4243 }), 'follow');
  assert.equal(followed.moved, true);
  assert.equal(followed.to, 'computer');
  c.ok(await c.run({ client: 'second', do: 'join', peer: 'founder' }), 'join');
  for (let i = 0; i < 4; i++) await c.sync('second');
  assert.equal((await c.status('second')).pending, 0, JSON.stringify(await c.status('second')));
  c.holds(await c.hub('founder', 'tree'), 'pinfounder', 'pinqueued', 'pinafter');
});

test('a vault comes home after its plan ended, with the edit that waited', { skip }, async t => {
  const c = await computers(t);
  const { lapse } = await c.born();
  await lapse();
  c.ok(await c.call('founder', 'command', c.pin('pinlapsed', 'fav:profile1')), 'command while lapsed');
  await c.sync('founder');
  const held = await c.status('founder');
  assert.equal(held.pending, 1);
  assert.equal(held.stopped, 'ENTITLEMENT_INACTIVE');
  c.ok(await c.move('founder', 'start', { direction: 'home' }), 'start');
  const { answer } = await c.steps('founder');
  assert.equal(answer.state, 'done', `${JSON.stringify(answer)}\n${JSON.stringify(c.state.requests.slice(-6))}`);
  await c.cameHome('founder', 'pinfounder', 'pinlapsed');
});

test('a computer uploads its Hub with a lost activate answer, and takes it home again', { skip }, async t => {
  const c = await computers(t);
  await c.hub('mac', 'confirmKit');
  await c.hub('mac', 'command', { command: { id: 'command-space', actor: { type: 'user' }, ops: [
    { op: 'node.create', id: 'profile1', type: 'profile', parent: 'root', pos: 'a', meta: { name: 'Default' } },
    { op: 'node.create', id: 'sa', type: 'space', parent: 'profile1', pos: 'a', meta: { name: 'Home' } }] } });
  await c.hub('mac', 'command', c.pin('pinhub', 'sa'));
  c.ok(await c.run({ client: 'mac', do: 'hubFile', text: 'a saved page' }), 'a saved page');

  c.ok(await c.move('mac', 'start', { direction: 'upload' }), 'start');
  c.state.drop = '/v2/hosting/activate';
  const up = await c.steps('mac');
  assert.equal(up.answer.state, 'done', `${JSON.stringify(up.answer)}\n${JSON.stringify(c.state.requests.slice(-6))}`);
  assert.ok(up.seen.includes('checking'), `The lost answer was settled by the outcome: ${up.seen}`);
  assert.equal(c.state.drop, null);
  c.ok(await c.run({ client: 'mac', do: 'reopen' }), 'the replica opens');
  for (let i = 0; i < 4; i++) await c.sync('mac');
  c.ok(await c.call('mac', 'command', c.pin('pincloud', 'sa')), 'an edit at the service');
  await c.synced('mac', 'sync at the service');
  c.holds(await c.call('mac', 'tree'), 'pinhub', 'pincloud');

  c.ok(await c.move('mac', 'clear'), 'clear');
  c.ok(await c.move('mac', 'start', { direction: 'home' }), 'start home');
  const home = await c.steps('mac');
  assert.equal(home.answer.state, 'done', `${JSON.stringify(home.answer)}\n${JSON.stringify(c.state.requests.slice(-6))}`);
  assert.equal(c.state.accounts.published.length, 2);
  c.ok(await c.run({ client: 'mac', do: 'openHome' }), 'the Hub opens');
  c.holds(await c.hub('mac', 'tree'), 'pinhub', 'pincloud');
  const files = (await c.run({ client: 'mac', do: 'files' })).files.map(file => file.text);
  assert.ok(files.includes('a saved page'), JSON.stringify(files));
});

test('a Hub that took over from another computer is uploaded on the chain and moves that lead to it', { skip }, async t => {
  const c = await computers(t);
  await c.hub('first', 'confirmKit');
  await c.hub('first', 'command', { command: { id: 'command-space', actor: { type: 'user' }, ops: [
    { op: 'node.create', id: 'profile1', type: 'profile', parent: 'root', pos: 'a', meta: { name: 'Default' } },
    { op: 'node.create', id: 'sa', type: 'space', parent: 'profile1', pos: 'a', meta: { name: 'Home' } }] } });
  await c.hub('first', 'command', c.pin('pinhub', 'sa'));
  c.ok(await c.run({ client: 'first', do: 'hubFile', text: 'a saved page' }), 'a saved page');
  // `mac` joins that Hub and takes over from it, with the calls the two browsers make.
  const code = await c.hub('first', 'pairingCode', { routes: [{ k: 'ip', host: '127.0.0.1', port: 4242 }] });
  c.ok(await c.run({ client: 'mac', do: 'join', peer: 'first' }), 'join');
  assert.equal((await c.run({ client: 'mac', do: 'pairStart', code: code.url })).state, 'pending');
  const { prompt } = await c.run({ client: 'first', do: 'prompt' });
  await c.hub('first', 'approve', { pairingId: prompt.pairingId });
  assert.equal((await c.run({ client: 'mac', do: 'pairPoll' })).state, 'approved');
  for (let i = 0; i < 4; i++) await c.sync('mac');
  const moveId = randomUUID();
  const ask = async (method, path, body) => {
    const reply = await c.run({ client: 'mac', do: 'hubCall', method, path, ...(body ? { body } : {}) });
    assert.equal(reply.status, 200, `${path}: ${JSON.stringify(reply)}`);
    return reply.body;
  };
  await ask('POST', '/v2/hub/move/begin', { v: 2, moveId, installation: 'a'.repeat(64), name: 'Second Mac', routes: [] });
  await ask('POST', '/v2/hub/move/freeze', { moveId });
  await c.hub('first', 'moveFreeze');
  await c.hub('first', 'moveOffered', { moveId, host: { devices: {}, deletedProfiles: [] } });
  const { moves } = await ask('GET', `/v2/hub/move/status?id=${moveId}`);
  await c.sync('mac');
  const bootstrap = await ask('GET', '/v2/bootstrap');
  c.ok(await c.run({ client: 'mac', do: 'takeOver', peer: 'first', moves, bootstrap }), 'take over');

  c.ok(await c.move('mac', 'start', { direction: 'upload' }), 'start');
  const { answer } = await c.steps('mac');
  assert.equal(answer.state, 'done', `${JSON.stringify(answer)}\n${JSON.stringify(c.state.requests.slice(-6))}`);
  c.ok(await c.run({ client: 'mac', do: 'reopen' }), 'the replica opens');
  for (let i = 0; i < 4; i++) await c.sync('mac');
  c.holds(await c.call('mac', 'tree'), 'pinhub');
});

test('a move home cancelled before the switch leaves Crescent Cloud serving', { skip }, async t => {
  const c = await computers(t);
  await c.born();
  c.ok(await c.move('founder', 'start', { direction: 'home' }), 'start');
  const paused = () => c.state.requests.some(request => request.path === '/v2/hosting/pause' && request.status === 200);
  await c.steps('founder', paused);
  assert.ok(paused(), 'Paused');
  c.ok(await c.move('founder', 'cancel'), 'cancel');
  const { answer } = await c.steps('founder');
  assert.equal(answer.state, 'cancelled', JSON.stringify(answer));
  assert.ok(!c.state.requests.some(request => request.path === '/v2/hosting/switch'));
  c.ok(await c.call('founder', 'command', c.pin('pinagain', 'fav:profile1')), 'a command');
  await c.synced('founder', 'the service serves');
  assert.equal(c.state.accounts.published.length, 0);
});

test('a move home whose booking never arrived is cancelled', { skip }, async t => {
  const c = await computers(t);
  await c.born();
  c.ok(await c.move('founder', 'start', { direction: 'home' }), 'start');
  c.state.unheard = 'prepare';
  await c.steps('founder', () => c.state.unheard === null);
  c.ok(await c.move('founder', 'cancel'), 'cancel');
  const { answer } = await c.steps('founder');
  assert.equal(answer.state, 'cancelled', JSON.stringify(answer));
  assert.equal(c.state.accounts.unbooked(), 1, 'Closed as a move never booked, on the member\'s proof');
  c.ok(await c.call('founder', 'command', c.pin('pinagain', 'fav:profile1')), 'a command');
  await c.synced('founder', 'the service serves');
});

test('a lost switch answer is settled by the outcome alone', { skip }, async t => {
  const c = await computers(t);
  await c.born();
  c.ok(await c.move('founder', 'start', { direction: 'home' }), 'start');
  c.state.drop = '/v2/hosting/switch';
  const lost = await c.steps('founder', answer => answer.state === 'checking');
  assert.equal(lost.answer.state, 'checking', JSON.stringify(lost.answer));
  assert.equal((await c.move('founder', 'cancel')).error, 'TOO_LATE');
  // While the service cannot be reached, nothing opens.
  c.state.offline = true;
  for (let i = 0; i < 3; i++) assert.equal((await c.move('founder', 'step')).state, 'checking');
  c.state.offline = false;
  const { answer } = await c.steps('founder');
  assert.equal(answer.state, 'done', `${JSON.stringify(answer)}\n${JSON.stringify(c.state.requests.slice(-6))}`);
  await c.cameHome('founder', 'pinfounder');
});

test('a lapsed vault without a Recovery Kit gets one, and then comes home', { skip }, async t => {
  const c = await computers(t);
  const { membership, lapse } = await c.born();
  const kit = membership.find(record => record.type === 'member.add' && record.role === 'recovery').device;
  c.ok(await c.run({ client: 'founder', do: 'revoke', device: kit }), 'the Kit is revoked');
  await c.synced('founder', 'founder sync');
  await lapse();
  c.ok(await c.move('founder', 'start', { direction: 'home' }), 'start');
  const shown = await c.steps('founder', answer => answer.state === 'kit' && answer.kit);
  assert.match(shown.answer.kit?.code ?? '', /^CRKIT2-/, JSON.stringify(shown.answer));
  assert.ok(!c.state.requests.some(request => request.path === '/v2/hosting/pause'), 'Nothing is paused before the Kit is saved');
  c.ok(await c.move('founder', 'kitSaved'), 'saved');
  const { answer } = await c.steps('founder');
  assert.equal(answer.state, 'done', `${JSON.stringify(answer)}\n${JSON.stringify(c.state.requests.slice(-6))}`);
  await c.cameHome('founder', 'pinfounder');
});

test('the sweep: a file unnamed for 30 of the vault\'s days is deleted, one that comes back is kept, and the Mac puts back one the service lost', { skip }, async t => {
  const c = await computers(t);
  // A vault made at Crescent Cloud on a Mac, on a plan that outlasts the days that pass here, and a phone that saves pages in it.
  const identity = await c.hosted('mac', 'prepare', { founder: true });
  await c.hosted('mac', 'proof', { account: accountId, installation: 'installation-hash' });
  const grant = await c.cloud.rpc('/provision', { accountId, vault: identity.vault, founder: identity.device, entitlement: { ...paid(), paidThrough: Date.now() + 400 * DAY } });
  assert.equal(grant.ok, true, JSON.stringify(grant));
  const bound = { vault: grant.vault, hubPublicKey: grant.hubPublicKey };
  await c.hosted('mac', 'bind', bound);
  const profile = { local: 'Default', profile: 'profile1', name: 'Default' };
  await c.hosted('mac', 'setup', profile);
  await c.hosted('mac', 'confirmKit', profile);
  const phone = async (action, more = {}) => c.ok(await c.run({ client: 'phone', do: action, ...more }), action);
  const approval = await c.hosted('mac', 'approve', await phone('phone'));
  await phone('phoneJoin', { args: { ...bound, record: approval.record, membership: approval.membership } });

  const put = async text => (await phone('phonePutFile', { text })).hash;
  const stored = async () => (await phone('phoneFiles')).blobs.map(file => file.hash);
  const edit = op => phone('phoneEdit', { ops: [op] });
  const capture = (hash, text) => ({ hash, bytes: text.length, key: Buffer.alloc(32, 7).toString('base64'), capturedAt: 1000, mode: 'page' });
  const save = (id, hash, text) => edit({ op: 'node.create', id, type: 'pin', parent: 'fav:profile1', pos: 'n', content: { url: 'https://example.com/' + id, title: id },
    capture: capture(hash, text) });
  const goes = await put('goes'), returns = await put('returns'), lost = await put('lost');
  await save('pingoes', goes, 'goes');
  await save('pinreturns', returns, 'returns');
  await save('pinlost', lost, 'lost');
  c.ok(await c.run({ client: 'mac', do: 'keepFile', text: 'lost' }), 'the Mac keeps a copy');
  await edit({ op: 'node.setCapture', id: 'pingoes', capture: null });
  await edit({ op: 'node.setCapture', id: 'pinreturns', capture: null });

  // Twelve of the vault's hours on (the most one sweep counts), level, and one round of the Mac's.
  const round = async () => {
    assert.equal((await c.cloud.mf.dispatchFetch(origin + '/__advance?ms=' + 12 * HOUR)).status, 200);
    c.ok(await c.run({ client: 'mac', do: 'advance', ms: 12 * HOUR }), 'the clocks move together');  // (the driver has one clock for all its computers)
    await c.synced('mac', 'level');
    const answer = await c.hosted('mac', 'sweep');
    assert.equal(answer.reported, true, JSON.stringify(answer));
    assert.equal(answer.touchedAll, false, 'The record is complete: ' + JSON.stringify(answer));
    return answer;
  };
  await c.synced('mac', 'level');
  const first = await c.hosted('mac', 'sweep');  // (what was named since the start is named)
  assert.equal(first.reported, true, JSON.stringify(first));
  assert.equal(first.named, 3, JSON.stringify(first));
  const before = c.state.requests.length;
  const early = await c.hosted('mac', 'sweep');
  assert.equal(early.reason, 'notDue', JSON.stringify(early));
  assert.deepEqual(c.state.requests.slice(before).map(request => `${request.method} ${request.path}`), ['GET /v2/sweep'], 'One question while nothing is due');

  // `goes` and `returns` are first found unnamed at the second round, so their 30 days end at the 62nd.
  for (let n = 2; n <= 61; n++) {
    await round();
    if (n === 40) {
      await phone('phoneSync');
      assert.equal(await put('returns'), returns);  // (a client puts a file again before it names it, SPEC 6.9)
      await edit({ op: 'node.setCapture', id: 'pinreturns', capture: capture(returns, 'returns') });
    }
  }
  assert.ok((await stored()).includes(goes), 'Not before 30 days');
  assert.equal((await round()).deleted, 1);
  for (let n = 63; n <= 70; n++) await round();
  const kept = await stored();
  assert.ok(!kept.includes(goes), 'Unnamed for 30 days: deleted');
  assert.ok(kept.includes(returns), 'Named again in time: kept');
  assert.ok(kept.includes(lost), 'Named all along: kept');

  // The service loses a file that a page names, and this Mac still has it.
  await phone('phoneDeleteFile', { hash: lost });
  assert.ok(!(await stored()).includes(lost));
  assert.equal((await round()).putBack, 1);
  assert.ok((await stored()).includes(lost), 'Put back');
});
