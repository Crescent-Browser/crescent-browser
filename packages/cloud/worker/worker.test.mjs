// Copyright 2026 Crescent Authors. MIT License.
import assert from 'node:assert/strict';
import { randomBytes } from 'node:crypto';
import { mkdtemp, readdir, readFile, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { DatabaseSync } from 'node:sqlite';
import test from 'node:test';
import { fileURLToPath } from 'node:url';
import { build } from 'esbuild';
import { Miniflare } from 'miniflare';
import { encode } from '../../protocol/src/cjson.mjs';
import { sha256, sign } from '../../protocol/src/crypto.mjs';
import { MAX_SNAPSHOT_BYTES, openSnapshot, snapshotSigningBytes } from '../../protocol/src/envelope.mjs';
import {
  acceptHostingTransfer, authorizeHostingTransfer, hostingTransferHash, offerHostingTransfer, refuseHostingTransfer,
  verifyHostingReceipt, verifyHostingRefusal,
} from '../../protocol/src/hosting-transfer.mjs';
import { uuid4 } from '../../protocol/src/ids.mjs';
import { addRecord, createRecord, recordHash, revokeRecord, ZERO_HASH } from '../../protocol/src/membership.mjs';
import { makeHubMove } from '../../protocol/src/hubmove.mjs';
import { requestHeaders, signRequest, verifyResponse } from '../../protocol/src/transport.mjs';
import { check } from '../../protocol/src/schemas.mjs';
import { commands, seal, snapshotOf, world } from '../../protocol/scripts/vectors/world.mjs';
import { cmd, folder, key, pin, profile, space } from '../../protocol/scripts/vectors/fixtures.mjs';
import { themePutCommand } from '../../protocol/src/themes.mjs';
import { SqliteHub } from '../../hub/hub.mjs';
import { acceptsCompletedBody, MAX_TRANSFER_MS, readBody } from './transport.mjs';
import { FILE_SWEEP_EVERY_MS, UNUSED_FILE_GRACE_MS } from './sweep.mjs';

test('authenticated transfer timing allows slow bodies, bounds stalls and preserves normal request freshness', async () => {
  const arrived = 1_000_000, proof = { timestamp: arrived };
  assert.equal(acceptsCompletedBody(proof, arrived, arrived + 360_000, true), true);
  assert.equal(acceptsCompletedBody(proof, arrived, arrived + 360_000, false), false);
  assert.equal(acceptsCompletedBody({ timestamp: arrived - 360_000 }, arrived, arrived + 1, true), false);
  assert.equal(acceptsCompletedBody(proof, arrived, arrived + MAX_TRANSFER_MS + 1, true), false);
  let cancelled = false;
  const body = new ReadableStream({ cancel() { cancelled = true; } });
  await assert.rejects(readBody({ headers: new Headers(), body }, 12, 5), /timeout/);
  assert.equal(cancelled, true);
});


const origin = 'https://sync.crescentbrowser.com';
const w = world();
const vault = w.create.vault;
const accountId = 'account-1';
const prefix = (id) => '/v2/vaults/' + id;
const scoped = (path) => prefix(vault) + path;
const entitlement = { revision: 1, plan: 'cloud', interval: 'month', state: 'active', paidThrough: Date.now() + 3600000 };
const bundle = build({
  entryPoints: [fileURLToPath(new URL('index.mjs', import.meta.url))],
  bundle: true,
  format: 'esm',
  platform: 'neutral',
  external: ['cloudflare:*', 'node:*'],
  write: false,
});
// The same Worker, reclaiming deleted R2 objects 0.5 s after a deletion instead of 60 s, so a test can watch the
// reclamation finish. Only this test bundle changes; the source stays as deployed.
const quickCollection = build({
  entryPoints: [fileURLToPath(new URL('index.mjs', import.meta.url))],
  bundle: true,
  format: 'esm',
  platform: 'neutral',
  external: ['cloudflare:*', 'node:*'],
  write: false,
  plugins: [{
    name: 'quick-collection',
    setup(builder) {
      builder.onLoad({ filter: /[\\/]worker[\\/]objects\.mjs$/ }, async ({ path }) => {
        const source = await readFile(path, 'utf8');
        const contents = source.replace('const GC_DELAY_MS = 60_000;', 'const GC_DELAY_MS = 500;');
        if (contents === source) throw new Error('objects.mjs no longer declares GC_DELAY_MS = 60_000');
        return { contents, loader: 'js', resolveDir: dirname(path) };
      });
    },
  }],
});

// The same Worker, keeping request nonces for 1.5 s instead of 10 minutes (25 for transfers), so that a new hosting's
// wait for the end of the retired hosting's replay window ends within a test. The window after a retirement is 1.5 s
// too instead of 25 minutes, and a new hosting refuses the requests signed up to 0.5 s after the retirement instead of
// 5 minutes after it. Only this test bundle changes.
const quickReplay = build({
  entryPoints: [fileURLToPath(new URL('index.mjs', import.meta.url))],
  bundle: true,
  format: 'esm',
  platform: 'neutral',
  external: ['cloudflare:*', 'node:*'],
  write: false,
  plugins: [{
    name: 'quick-replay',
    setup(builder) {
      builder.onLoad({ filter: /[\\/]worker[\\/]transport\.mjs$/ }, async ({ path }) => {
        const source = await readFile(path, 'utf8');
        let contents = source.replace('now + 2 * CLOCK_SKEW_MS + (transfer ? MAX_TRANSFER_MS : 0)', 'now + 1_500');
        if (contents === source) throw new Error('transport.mjs no longer keeps nonces for 2 * CLOCK_SKEW_MS');
        for (const [from, to] of [['RETIRED_SIGNATURE_MS = CLOCK_SKEW_MS;', 'RETIRED_SIGNATURE_MS = 500;'],
          ['RETIREMENT_WINDOW_MS = 2 * CLOCK_SKEW_MS + MAX_TRANSFER_MS;', 'RETIREMENT_WINDOW_MS = 1_500;']]) {
          if (!contents.includes(from)) throw new Error('transport.mjs no longer says ' + from);
          contents = contents.replace(from, to);
        }
        return { contents, loader: 'js', resolveDir: dirname(path) };
      });
    },
  }],
});

// The same Worker, waiting an hour instead of a second between two batches of a retired vault's purge, so that a test
// can stop it after its first batch. Only this test bundle changes.
const slowPurge = build({
  entryPoints: [fileURLToPath(new URL('index.mjs', import.meta.url))],
  bundle: true,
  format: 'esm',
  platform: 'neutral',
  external: ['cloudflare:*', 'node:*'],
  write: false,
  plugins: [{
    name: 'slow-purge',
    setup(builder) {
      builder.onLoad({ filter: /[\\/]worker[\\/]vault\.mjs$/ }, async ({ path }) => {
        const source = await readFile(path, 'utf8');
        const batch = 'if (remaining) {\n      await this.#objects.arm(Date.now() + 1_000);';
        if (!source.includes(batch)) throw new Error('vault.mjs no longer arms the next purge batch a second later');
        return { contents: source.replace(batch, batch.replace('1_000', '3_600_000')), loader: 'js', resolveDir: dirname(path) };
      });
    },
  }],
});

// The same Worker, closing a paused move home 1.5 s after its pause instead of 15 minutes, so that a test can watch a
// stalled move home close by itself. Only this test bundle changes.
const quickPause = build({
  entryPoints: [fileURLToPath(new URL('index.mjs', import.meta.url))],
  bundle: true,
  format: 'esm',
  platform: 'neutral',
  external: ['cloudflare:*', 'node:*'],
  write: false,
  plugins: [{
    name: 'quick-pause',
    setup(builder) {
      builder.onLoad({ filter: /[\\/]worker[\\/]hosting\.mjs$/ }, async ({ path }) => {
        const source = await readFile(path, 'utf8');
        const contents = source.replace('export const PAUSE_MS = 15 * 60 * 1000;', 'export const PAUSE_MS = 1_500;');
        if (contents === source) throw new Error('hosting.mjs no longer pauses for 15 minutes');
        return { contents, loader: 'js', resolveDir: dirname(path) };
      });
    },
  }],
});

// The same Worker, reclaiming deleted R2 objects a second after a deletion and closing a paused move home 2 s after its
// pause, so that a test can watch the pause's deadline wait behind the earlier reclamation alarm. Only this bundle changes.
const quickPauseBehindCollection = build({
  entryPoints: [fileURLToPath(new URL('index.mjs', import.meta.url))],
  bundle: true,
  format: 'esm',
  platform: 'neutral',
  external: ['cloudflare:*', 'node:*'],
  write: false,
  plugins: [{
    name: 'quick-pause-behind-collection',
    setup(builder) {
      for (const [file, from, to] of [['objects', 'const GC_DELAY_MS = 60_000;', 'const GC_DELAY_MS = 1_000;'],
        ['hosting', 'export const PAUSE_MS = 15 * 60 * 1000;', 'export const PAUSE_MS = 2_000;']]) {
        builder.onLoad({ filter: new RegExp(`[\\\\/]worker[\\\\/]${file}\\.mjs$`) }, async ({ path }) => {
          const source = await readFile(path, 'utf8');
          const contents = source.replace(from, to);
          if (contents === source) throw new Error(`${file}.mjs no longer says ${from}`);
          return { contents, loader: 'js', resolveDir: dirname(path) };
        });
      }
    },
  }],
});

async function start(directory, workerOrigin = origin, script = bundle) {
  const mf = new Miniflare({
    cf: false,
    workers: [{
      name: 'crescent-sync',
      modules: true,
      script: (await script).outputFiles[0].text,
      compatibilityDate: '2026-07-01',
      compatibilityFlags: ['nodejs_compat'],
      bindings: { SYNC_ORIGIN: workerOrigin },
      durableObjects: { VAULTS: { className: 'HostedVault', useSQLite: true } },
      r2Buckets: ['FILES'],
    }, {
      name: 'accounts',
      modules: true,
      compatibilityDate: '2026-07-01',
      serviceBindings: { SYNC: { name: 'crescent-sync', entrypoint: 'AccountProvisioning' } },
      script: `export default {
        async fetch(request, env) {
          const input = await request.json();
          const path = new URL(request.url).pathname;
          if (path === '/provision') return Response.json(await env.SYNC.provision(input));
          if (path === '/announce-join') return Response.json(await env.SYNC.announceJoin(input));
          if (path === '/retire') return Response.json(await env.SYNC.retire(input));
          if (path === '/prepare-transfer') return Response.json(await env.SYNC.prepareTransfer(input));
          if (path === '/stop') return Response.json(await env.SYNC.stop(input));
          if (path === '/outcome') return Response.json(await env.SYNC.outcome(input));
          if (path === '/ack') return Response.json(await env.SYNC.ack(input));
          if (path === '/verify-placement-claim') return Response.json(await env.SYNC.verifyPlacementClaim(input));
          if (path === '/verify-move-member') return Response.json(await env.SYNC.verifyMoveMember(input));
          // One of the two verification calls with exactly these arguments: none, null, or anything else.
          if (path === '/verify-raw' && ['verifyPlacementClaim', 'verifyMoveMember'].includes(input.method)) {
            return Response.json(await env.SYNC[input.method](...input.args));
          }
          return Response.json(await env.SYNC.updateEntitlement(input));
        }
      };`,
    }],
    durableObjectsPersist: directory && join(directory, 'do'),
    r2Persist: directory && join(directory, 'r2'),
  });
  try {
    await mf.ready;
  } catch (error) {
    await mf.dispose();
    throw error;
  }
  const accounts = await mf.getWorker('accounts');
  const rpc = async (path, input) => {
    const response = await accounts.fetch('https://accounts.test' + path, { method: 'POST', body: JSON.stringify(input) });
    assert.equal(response.status, 200, await response.clone().text());
    return response.json();
  };
  return {
    mf,
    provision: (overrides = {}) => rpc('/provision', { accountId, vault, founder: w.create.device, entitlement, ...overrides }),
    update: (update, overrides = {}) => rpc('/update', { accountId, vault, entitlement: update, ...overrides }),
    announceJoin: (overrides = {}) => rpc('/announce-join', { accountId, vault, ...overrides }),
    // The accounts service retires a copy the vault left (reason moved, with the move) or deletes it at day 90 (purge).
    retire: (overrides = {}) => rpc('/retire', { accountId, vault, reason: 'purge', ...overrides }),
    prepareTransfer: (input) => rpc('/prepare-transfer', { accountId, vault, founder: w.create.device, entitlement, ...input }),
    // A person's Keep, or any other end the accounts service decides, of a move that has not finished.
    stop: (input) => rpc('/stop', { accountId, vault, reason: 'kept', ...input }),
    outcome: (input) => rpc('/outcome', { accountId, vault, ...input }),
    ack: (input) => rpc('/ack', { accountId, vault, ...input }),
    // The raw answer of a private call the entry point refuses as malformed (it throws).
    refused: async (path, input) => {
      try {
        return (await accounts.fetch('https://accounts.test' + path, { method: 'POST',
          body: JSON.stringify({ accountId, vault, ...input }) })).status;
      } catch (error) {
        // Miniflare hands the entry point's exception to the caller.
        if (error?.name === 'TypeError') return 500;
        throw error;
      }
    },
    verifyPlacementClaim: (input) => rpc('/verify-placement-claim', { accountId, vault, ...input }),
    verifyMoveMember: (input) => rpc('/verify-move-member', { accountId, vault, ...input }),
    verifyRaw: (method, args) => rpc('/verify-raw', { method, args }),
    fetch: (path, init) => mf.dispatchFetch(workerOrigin + path, init),
    close: () => mf.dispose(),
  };
}

function makeRequest(key, method, path, payload, more = {}) {
  const body = payload === undefined ? Buffer.alloc(0) : Buffer.isBuffer(payload) ? payload : Buffer.from(encode(payload));
  const parts = { method, path, body, timestamp: Date.now(), nonce: randomBytes(16).toString('base64'), device: key.device, ...more };
  const signature = signRequest(key, parts);
  return {
    signature,
    init: {
      method,
      headers: requestHeaders(parts, signature),
      ...(method === 'GET' ? {} : { body }),
    },
  };
}

function api(instance, signerKey, vaultId = vault) {
  return async (key, method, path, payload, { status = 200, websocket = false } = {}) => {
    const target = prefix(vaultId) + path;
    const { signature, init } = makeRequest(key, method, target, payload);
    if (websocket) init.headers.Upgrade = 'websocket';
    const response = await instance.fetch(target, init);
    const body = status === 101 ? Buffer.alloc(0) : Buffer.from(await response.arrayBuffer());
    assert.equal(response.status, status, body.toString().slice(0, 250));
    assert.ok(verifyResponse(Buffer.from(signerKey, 'base64'), { requestSignature: signature, status, body },
      response.headers.get('Crescent-Hub-Signature')));
    if (status === 101) return response.webSocket;
    return response.headers.get('Content-Type') === 'application/octet-stream' ? body : JSON.parse(body);
  };
}

// The move-scoped routes (switch, outcome, acknowledge): signed by the computer's own transport key, the pin its booking
// gave it, and answered unsigned, also after the hosting is retired and purged.
async function moveCall(instance, signer, path, payload, { status = 200 } = {}) {
  const target = scoped(path);
  const { init } = makeRequest(signer, 'POST', target, payload);
  const response = await instance.fetch(target, init);
  const text = await response.text();
  assert.equal(response.status, status, text.slice(0, 250));
  assert.equal(response.headers.get('Crescent-Hub-Signature'), null);
  return JSON.parse(text);
}

async function initialized(instance) {
  const provisioned = await instance.provision();
  assert.equal(provisioned.ok, true);
  const call = api(instance, provisioned.hubPublicKey);
  assert.equal((await call(w.k.desktop, 'POST', '/v2/vault', w.create)).seq, 1);
  assert.equal((await call(w.k.desktop, 'POST', '/v2/members', w.addRecovery)).seq, 2);
  assert.equal((await call(w.k.desktop, 'POST', '/v2/members', w.addPhone1)).seq, 3);
  return { provisioned, call };
}

test('public routing fails closed and scoped proofs, nonces and pinned signer survive restart', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-'));
  let instance = await start(directory);
  t.after(async () => {
    await instance.close();
    await rm(directory, { recursive: true, force: true });
  });
  assert.equal((await instance.fetch('/provision', { method: 'POST' })).status, 404);
  assert.equal((await instance.fetch(scoped('/lab/call'), { method: 'POST' })).status, 404);
  assert.equal((await instance.fetch(scoped('/v2/bootstrap'))).status, 404);
  const { provisioned, call } = await initialized(instance);
  assert.deepEqual(await instance.provision(), provisioned);
  assert.equal((await instance.provision({ accountId: 'account-2' })).error, 'VAULT_BINDING_CONFLICT');
  assert.equal((await instance.update({ ...entitlement, revision: 2 }, { accountId: 'account-2' })).error, 'NOT_FOUND');
  assert.equal((await instance.update({ ...entitlement, plan: 'cloud-plus' })).error, 'BILLING_REVISION_CONFLICT');
  assert.equal((await instance.fetch(scoped('/v2/bootstrap'), {
    headers: { 'Crescent-Device': w.k.desktop.device, 'Crescent-Account': accountId },
  })).status, 401);
  const other = createRecord({ key: w.k.desktop, nonce: Buffer.alloc(16, 0x32) });
  const otherProvisioned = await instance.provision({ vault: other.vault, accountId: 'account-2' });
  assert.notEqual(otherProvisioned.hubPublicKey, provisioned.hubPublicKey);
  await api(instance, otherProvisioned.hubPublicKey, other.vault)(w.k.desktop, 'POST', '/v2/vault', other);
  const target = scoped('/v2/ops?after=2&limit=1');
  const { init } = makeRequest(w.k.desktop, 'GET', target);
  assert.equal((await instance.fetch(prefix(other.vault) + '/v2/ops?after=2&limit=1', init)).status, 401);
  assert.equal((await instance.fetch(scoped('/v2/ops?after=2&limit=2'), init)).status, 401);
  assert.equal((await instance.fetch(target, init)).status, 200);
  assert.equal((await instance.fetch(target, init)).status, 401);
  const { init: old } = makeRequest(w.k.desktop, 'GET', target, undefined, { timestamp: Date.now() - 301000 });
  assert.equal((await instance.fetch(target, old)).status, 401);
  assert.equal((await call(w.k.phone1, 'GET', '/v2/bootstrap')).membership.length, 3);
  const append = seal(w, 'desktop', 1, 1, commands().d[0]);
  assert.deepEqual(await call(w.k.desktop, 'POST', '/v2/ops', append), { seq: 4, duplicate: false });
  await instance.close();
  instance = await start(directory);
  assert.equal((await instance.fetch(target, init)).status, 401);
  assert.deepEqual(await instance.provision(), provisioned);
  assert.deepEqual(await api(instance, provisioned.hubPublicKey)(w.k.desktop, 'POST', '/v2/ops', append), { seq: 4, duplicate: true });
});

test('sealed file lifecycle, snapshot quota accounting, paged pull and notifications use the signed wire', async (t) => {
  const instance = await start();
  t.after(instance.close);
  const { call } = await initialized(instance);
  const phone = w.k.phone1;
  const desktop = w.k.desktop;
  const socket = await call(phone, 'GET', '/v2/watch', undefined, { status: 101, websocket: true });
  socket.accept();
  const message = () => new Promise((resolve) => socket.addEventListener('message', (event) => resolve(event.data), { once: true }));
  const changed = message();
  const command = commands().d[0];
  const envelope = seal(w, 'desktop', 1, 1, command);
  assert.deepEqual(await call(desktop, 'POST', '/v2/ops/batch', { envelopes: [envelope, seal(w, 'desktop', 1, 3, commands().d[2])] }),
    { receipts: [{ seq: 4, duplicate: false }], error: 'DEVICE_SEQ_GAP', expected: 2 });
  assert.equal(await changed, 'changed');
  // A device asks to join: the connected members are told, and only for the vault, account and hosting it is about.
  const joining = message();
  assert.deepEqual(await instance.announceJoin({ accountId: 'someone-else' }), { ok: false, error: 'NOT_FOUND' });
  assert.deepEqual(await instance.announceJoin({ generation: 2 }), { ok: false, error: 'NOT_FOUND' });
  assert.deepEqual(await instance.announceJoin(), { ok: true });
  assert.equal(await joining, 'joining');
  assert.equal((await call(phone, 'GET', '/v2/ops?after=3&limit=1')).entries[0].envelope.device, desktop.device);
  const snapshot = snapshotOf(w, 'desktop', 4, 1, 3, { [desktop.device]: 1 },
    [{ seq: 4, device: desktop.device, command }], 'worker-snapshot');
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', snapshot), { stored: true });
  assert.deepEqual(await call(phone, 'GET', '/v2/snapshot'), snapshot);
  assert.deepEqual((await call(phone, 'GET', '/v2/bootstrap')).snapshot, snapshot);
  assert.deepEqual(await call(desktop, 'POST', '/v2/ack', { seq: 4 }), { acked: 4 });
  assert.deepEqual(await call(phone, 'POST', '/v2/ack', { seq: 4 }), { acked: 4 });
  assert.equal((await call(phone, 'GET', '/v2/ops?after=3', undefined, { status: 410 })).error, 'STALE_CURSOR');
  const sealed = Buffer.from('opaque ciphertext fixture');
  const hash = sha256(sealed).toString('hex');
  const file = '/v2/blob/' + hash;
  assert.equal((await call(desktop, 'PUT', file, Buffer.from('wrong bytes'), { status: 400 })).error, 'BLOB_MISMATCH');
  assert.deepEqual(await call(desktop, 'PUT', file, sealed), { stored: true });
  assert.deepEqual(await call(desktop, 'PUT', file, sealed), { stored: false });
  assert.deepEqual(await call(phone, 'GET', file), sealed);
  assert.deepEqual(await call(phone, 'GET', '/v2/blobs?after=&limit=1'), { blobs: [{ hash, bytes: sealed.length }], more: false });
  assert.equal((await call(phone, 'GET', '/v2/status')).bytes, Buffer.byteLength(encode(snapshot)) + sealed.length);
  assert.deepEqual(await call(phone, 'DELETE', file), { deleted: true });
  assert.deepEqual(await call(phone, 'DELETE', file), { deleted: false });
  assert.equal((await call(phone, 'GET', file, undefined, { status: 404 })).error, 'NOT_FOUND');
  assert.equal((await call(phone, 'GET', '/v2/status')).bytes, Buffer.byteLength(encode(snapshot)));
  const revoked = message();
  assert.equal((await call(desktop, 'POST', '/v2/members', w.revokeAfterPhone1)).epoch, 2);
  assert.equal(await revoked, 'revoked');
  assert.equal((await call(phone, 'GET', '/v2/bootstrap', undefined, { status: 403 })).error, 'DEVICE_REVOKED');
});

test('two and six ordinary seat limits, monotonic plan changes, downgrade and atomic lapsed recovery', async (t) => {
  const instance = await start();
  t.after(instance.close);
  const { call } = await initialized(instance);
  const { desktop, phone1, phone2, recovery } = w.k;
  assert.equal((await call(phone1, 'POST', '/v2/members', w.addPhone2, { status: 403 })).error, 'DEVICE_LIMIT');
  const downgrade = { ...entitlement, revision: 3 };
  const plus = { ...entitlement, revision: 2, plan: 'cloud-plus' };
  assert.deepEqual(await instance.update(plus), { ok: true, applied: true });
  assert.equal((await call(phone1, 'POST', '/v2/members', w.addPhone2)).seq, 4);
  let last = w.addPhone2;
  for (let seat = 4; seat <= 7; seat++) {
    const next = addRecord({ vault, prev: last, index: last.index + 1, epoch: 1, signerKey: desktop,
      publicKey: key('worker-seat-' + seat).publicKey, vaultKey: w.K[1] });
    if (seat === 7) {
      assert.equal((await call(desktop, 'POST', '/v2/members', next, { status: 403 })).error, 'DEVICE_LIMIT');
    } else {
      assert.equal((await call(desktop, 'POST', '/v2/members', next)).seq, next.index);
      last = next;
    }
  }
  assert.deepEqual(await instance.update(downgrade), { ok: true, applied: true });
  assert.deepEqual(await instance.update(plus), { ok: true, applied: false });
  assert.equal((await call(phone2, 'GET', '/v2/status')).seats, 6);
  assert.equal((await call(phone2, 'GET', '/v2/bootstrap')).epoch, 1);
  assert.equal((await call(phone1, 'POST', '/v2/members', w.addPhone2)).duplicate, true);

  assert.deepEqual(await instance.update({ ...downgrade, revision: 4, state: 'lapsed' }), { ok: true, applied: true });
  assert.equal((await call(desktop, 'POST', '/v2/ack', { seq: last.index }, { status: 403 })).error, 'ENTITLEMENT_INACTIVE');
  assert.equal((await call(recovery, 'GET', '/v2/bootstrap')).epoch, 1);
  assert.equal((await call(recovery, 'GET', '/v2/blobs', undefined, { status: 401 })).error, 'UNAUTHORIZED');
  const replacement = { ...key('worker-replacement'), name: 'replacement' };
  const record = addRecord({ vault, prev: last, index: last.index + 1, epoch: 1, signerKey: recovery,
    publicKey: replacement.publicKey, vaultKey: w.K[1] });
  const remaining = [desktop, phone2, recovery, replacement, ...[4, 5, 6].map((n) => key('worker-seat-' + n))];
  const revoke = revokeRecord({ vault, prev: record, index: record.index + 1, newEpoch: 2,
    signerKey: replacement, device: phone1.device, remaining, newVaultKey: w.K[2] });
  const recoveryWorld = { ...w, k: { ...w.k, replacement } };
  const checkpoint = snapshotOf(recoveryWorld, 'replacement', revoke.index, 2, revoke.index, {}, [], 'worker-lapsed-replacement');
  const invalid = snapshotOf(recoveryWorld, 'replacement', revoke.index + 1, 2, revoke.index, {}, [], 'worker-invalid-replacement');
  assert.equal((await call(recovery, 'POST', '/v2/recover', { record, revoke, checkpoint: invalid }, { status: 400 })).error, 'BAD_SNAPSHOT');
  assert.equal((await call(phone1, 'GET', '/v2/bootstrap')).membership.length, last.index);
  assert.equal((await call(recovery, 'POST', '/v2/recover', { record, revoke, checkpoint })).seq, revoke.index);
  assert.equal((await call(recovery, 'POST', '/v2/recover', { record, revoke, checkpoint })).duplicate, true);
  assert.deepEqual((await call(replacement, 'GET', '/v2/bootstrap')).snapshot, checkpoint);
  assert.equal((await call(replacement, 'GET', '/v2/status')).seats, 6);
  assert.equal((await call(phone1, 'GET', '/v2/bootstrap', undefined, { status: 403 })).error, 'DEVICE_REVOKED');
});

test('retirement fences immediately and purges only that vault, including abandoned R2 objects', async (t) => {
  const instance = await start();
  t.after(instance.close);
  const { call } = await initialized(instance);
  const other = createRecord({ key: w.k.desktop, nonce: Buffer.alloc(16, 0x66) });
  const provisioned = await instance.provision({ vault: other.vault, accountId: 'account-2' });
  const otherCall = api(instance, provisioned.hubPublicKey, other.vault);
  await otherCall(w.k.desktop, 'POST', '/v2/vault', other);
  const namespace = await instance.mf.getDurableObjectNamespace('VAULTS', 'crescent-sync');
  const bucket = await instance.mf.getR2Bucket('FILES', 'crescent-sync');
  const root = namespace.idFromName(vault).toString() + '/';
  const otherRoot = namespace.idFromName(other.vault).toString() + '/';
  const ciphertext = Buffer.from('retirement fixture');
  const hash = sha256(ciphertext).toString('hex');
  const path = '/v2/blob/' + hash;
  await call(w.k.desktop, 'PUT', path, ciphertext);
  await otherCall(w.k.desktop, 'PUT', path, ciphertext);
  await bucket.put(root + 'unreferenced-checkpoint', ciphertext);
  assert.equal((await bucket.list({ prefix: root })).objects.length, 2);
  // Enough ordinary reads to leave more than one bounded batch of live nonce rows.
  for (let group = 0; group < 12; group++) {
    await Promise.all(Array.from({ length: 12 }, () => call(w.k.desktop, 'GET', '/v2/ops?after=3&limit=1')));
  }
  assert.equal((await instance.retire({ accountId: 'account-2' })).error, 'NOT_FOUND');
  assert.deepEqual(await instance.retire(), { ok: true });
  assert.equal((await instance.fetch(scoped('/v2/hello'))).status, 404);
  assert.equal((await instance.provision()).error, 'VAULT_RETIRED');
  for (let attempt = 0; attempt < 70; attempt++) {
    if (!(await bucket.list({ prefix: root })).objects.length) break;
    await new Promise((resolve) => setTimeout(resolve, 100));
  }
  assert.deepEqual((await bucket.list({ prefix: root })).objects, []);
  assert.equal((await bucket.list({ prefix: otherRoot })).objects.length, 1);
  assert.deepEqual(await otherCall(w.k.desktop, 'GET', path), ciphertext);
  assert.deepEqual(await instance.retire(), { ok: true });
  assert.equal((await instance.provision()).error, 'VAULT_RETIRED');
  const pending = createRecord({ key: w.k.desktop, nonce: Buffer.alloc(16, 0x84) }).vault;
  assert.deepEqual(await instance.retire({ vault: pending, accountId: 'account-pending' }), { ok: true });
  assert.equal((await instance.provision({ vault: pending, accountId: 'account-pending' })).error, 'VAULT_RETIRED');
});

test('a protocol-maximum sealed checkpoint round trips outside SQLite', async (t) => {
  const instance = await start();
  t.after(instance.close);
  const { call } = await initialized(instance);
  const key = w.k.desktop;
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'worker-large-checkpoint');
  // The payload stays opaque to the Hub. Keep it synthetic and span the transport limit.
  checkpoint.ciphertext = Buffer.alloc(MAX_SNAPSHOT_BYTES, 0xa3).toString('base64');
  checkpoint.signature = sign(key.privateKey, key.publicKey, snapshotSigningBytes(checkpoint)).toString('base64');
  assert.deepEqual(await call(key, 'PUT', '/v2/snapshot', checkpoint), { stored: true });
  const response = await call(w.k.phone1, 'GET', '/v2/bootstrap');
  assert.equal(response.snapshot.ciphertext, checkpoint.ciphertext);
  assert.equal(response.snapshot.signature, checkpoint.signature);
  assert.equal((await call(key, 'GET', '/v2/status')).bytes, Buffer.byteLength(encode(checkpoint)));
});

test('quota refuses growth atomically at the real plan limit and reuses capacity after deletion', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-quota-'));
  let instance = await start(directory);
  t.after(async () => {
    await instance.close();
    await rm(directory, { recursive: true, force: true });
  });
  const { provisioned } = await initialized(instance);
  await instance.close();
  // Precharge a synthetic retained-data fixture. Requests still exercise the real 1 GB cap.
  const files = await readdir(join(directory, 'do'), { withFileTypes: true, recursive: true });
  let charged = false;
  for (const file of files) {
    if (!file.isFile() || !file.name.endsWith('.sqlite')) continue;
    const db = new DatabaseSync(join(file.parentPath, file.name));
    try {
      const usage = db.prepare("SELECT 1 FROM sqlite_master WHERE name = 'hosted_usage'").get();
      if (!usage) continue;
      db.prepare('UPDATE hosted_usage SET file_bytes = ? WHERE id = 1').run(1_000_000_000 - 1024);
      charged = true;
      break;
    } finally {
      db.close();
    }
  }
  assert.equal(charged, true);
  instance = await start(directory);
  const call = api(instance, provisioned.hubPublicKey);
  const { desktop } = w.k;
  const ciphertext = Buffer.alloc(1024);
  const file = '/v2/blob/' + sha256(ciphertext).toString('hex');
  const upload = await call(desktop, 'PUT', file, ciphertext);
  assert.equal(upload.stored, true);
  const more = Buffer.from('more');
  const moreFile = '/v2/blob/' + sha256(more).toString('hex');
  assert.equal((await call(desktop, 'PUT', moreFile, more, { status: 507 })).error, 'STORAGE_FULL');
  const envelope = seal(w, 'desktop', 1, 1, commands().d[0]);
  assert.equal((await call(desktop, 'POST', '/v2/ops', envelope, { status: 507 })).error, 'STORAGE_FULL');
  assert.equal((await call(desktop, 'GET', '/v2/bootstrap')).head, 3);
  assert.equal((await call(desktop, 'GET', '/v2/status')).bytes, 1_000_000_000);
  assert.deepEqual(await call(desktop, 'DELETE', file), { deleted: true });
  assert.deepEqual(await call(desktop, 'POST', '/v2/ops', envelope), { seq: 4, duplicate: false });
});

test('the dev configuration accepts only its own origin', async (t) => {
  const instance = await start(undefined, 'https://sync-dev.crescentbrowser.com');
  t.after(instance.close);
  const { call } = await initialized(instance);
  assert.equal((await instance.mf.dispatchFetch(origin + scoped('/v2/hello'))).status, 404);
  assert.equal((await call(w.k.phone1, 'GET', '/v2/bootstrap')).head, 3);
});

// A personal Hub in a test directory, opened for each call. `transfer(peerKey)` runs one hosting transfer step on it as
// the computer whose transport key is `hubKey`, for the authenticated ordinary device `device`; peerKey is the pin of
// the Cloud hosting on the other side.
function personal(path, { hubKey = w.k.desktop, device = w.k.desktop.device } = {}) {
  const local = (run) => {
    const hub = new SqliteHub(path);
    try { return run(hub); } finally { hub.close(); }
  };
  const transfer = (peerKey, context = {}) => (operation, input) => local((hub) => hub.hostingTransfer(operation, input,
    { hubKey, peerKey, device, vault, ...context }, Date.now()));
  return { local, transfer };
}

// A sealed file fixture: its bytes, hash and blob path.
function fixture(name) {
  const bytes = Buffer.from('sealed sweep fixture: ' + name);
  const hash = sha256(bytes).toString('hex');
  return { bytes, hash, path: '/v2/blob/' + hash };
}
const inventory = (files) => files.map(({ hash, bytes }) => ({ hash, bytes: bytes.length })).sort((a, b) => a.hash < b.hash ? -1 : 1);
const settle = async (done) => {
  for (let attempt = 0; attempt < 100 && !await done(); attempt++) await new Promise((resolve) => setTimeout(resolve, 100));
  assert.ok(await done());
};

test('an upload is checked before the computer freezes, signed by Cloud last only while paid, and answered the same receipt again', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-upload-'));
  let instance = await start(directory);
  t.after(async () => { await instance.close(); await rm(directory, { recursive: true, force: true }); });
  const { desktop, phone1, recovery } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'worker-transfer');
  const { local, transfer } = personal(join(directory, 'personal.sqlite'));
  const encrypted = Buffer.from('sealed file used by the transfer fixture');
  const hash = sha256(encrypted).toString('hex');
  const blobPath = '/v2/blob/' + hash;
  const files = [{ hash, bytes: encrypted.length }];
  const now = Date.now();
  local((hub) => {
    assert.equal(hub.createVault(w.create, now).seq, 1);
    assert.equal(hub.appendMember(w.addRecovery, now).seq, 2);
    assert.equal(hub.appendMember(w.addPhone1, now).seq, 3);
    assert.equal(hub.putSnapshot(checkpoint, now).stored, true);
    assert.equal(hub.putBlob(desktop.device, hash, encrypted.toString('base64'), now).stored, true);
  });
  const moveId = uuid4();
  const inbound = { moveId, direction: 'to-cloud', sourcePublicKey: desktop.publicKey.toString('base64') };
  assert.equal((await instance.fetch(scoped('/v2/hosting/prepare'), { method: 'POST' })).status, 404);
  const pin = await instance.prepareTransfer(inbound);
  assert.equal(pin.ok, true);
  assert.deepEqual(await instance.prepareTransfer(inbound), pin);
  assert.equal((await instance.prepareTransfer({ ...inbound, accountId: 'other-account' })).error, 'VAULT_BINDING_CONFLICT');
  assert.equal((await instance.prepareTransfer({ ...inbound, sourcePublicKey: phone1.publicKey.toString('base64') })).error,
    'VAULT_BINDING_CONFLICT');
  // Only a move home names its member.
  assert.equal(await instance.refused('/prepare-transfer', { ...inbound, founder: w.create.device, entitlement,
    member: desktop.device }), 500);
  // Until its terminal step the move is open, and the accounts service has nothing to record.
  assert.deepEqual(await instance.outcome({ moveId }),
    { ok: true, outcome: { moveId, direction: 'to-cloud', generation: 1, result: 'open', state: 'registered',
      recorded: false, acknowledged: false, released: false } });
  assert.equal((await instance.ack({ moveId })).error, 'NOT_READY');
  const hostedKey = Buffer.from(pin.hubPublicKey, 'base64');
  const toCloud = transfer(hostedKey);
  let call = api(instance, pin.hubPublicKey);
  assert.equal((await call(desktop, 'POST', '/v2/vault', w.create, { status: 409 })).error, 'MOVE_IN_PROGRESS');
  const intent = authorizeHostingTransfer({ source: desktop.publicKey, destination: hostedKey,
    member: desktop.device, memberKey: desktop, moveId, membership, checkpoint, files });
  // The preflight runs before the computer freezes its own writes, so a refusal costs it nothing.
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/preflight', { intent, membership, checkpoint }), { ready: true });
  assert.equal(toCloud('status', {}).state, null);
  const { offer } = toCloud('freeze', { intent });
  assert.equal(local((hub) => hub.deleteBlob(desktop.device, hash)).error, 'MOVE_IN_PROGRESS');
  const request = { offer, membership, checkpoint };
  const otherProof = makeRequest(phone1, 'POST', scoped('/v2/hosting/prepare'), request);
  assert.equal((await instance.fetch(scoped('/v2/hosting/prepare'), otherProof.init)).status, 401);
  const fake = { ...offer, sourceSignature: offer.memberSignature };
  assert.equal((await call(desktop, 'POST', '/v2/hosting/prepare', { ...request, offer: fake }, { status: 400 })).error,
    'BAD_HOSTING_TRANSFER');
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/prepare', request), { staged: true });
  assert.equal((await call(desktop, 'GET', '/v2/hosting/status')).state.phase, 'staged');
  const draftRead = makeRequest(desktop, 'GET', scoped('/v2/bootstrap'));
  assert.equal((await instance.fetch(scoped('/v2/bootstrap'), draftRead.init)).status, 401);
  const stagePath = '/v2/hosting/' + moveId + '/blob/' + hash;
  await instance.close();
  instance = await start(directory);
  call = api(instance, pin.hubPublicKey);
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/prepare', request), { staged: true });
  assert.equal((await call(desktop, 'POST', '/v2/hosting/activate', { moveId }, { status: 400 })).error, 'BAD_HOSTING_TRANSFER');
  assert.equal((await call(desktop, 'PUT', stagePath, Buffer.from('different'), { status: 400 })).error, 'BLOB_MISMATCH');
  assert.deepEqual(await call(desktop, 'PUT', stagePath, encrypted), { stored: true });
  assert.deepEqual(await call(desktop, 'PUT', stagePath, encrypted), { stored: false });
  const r2 = await instance.mf.getR2Bucket('FILES', 'crescent-sync');
  const object = (await r2.list()).objects.find((entry) => entry.key.includes('/hosting/' + moveId + '/files/'));
  assert.ok(object);
  await r2.delete(object.key);
  assert.equal((await call(desktop, 'POST', '/v2/hosting/activate', { moveId }, { status: 409 })).error, 'NOT_READY');
  // The second re-review's R6: the outcome is open and staged, and retrying activation alone never repairs the file it
  // reported missing. The computer, still frozen, rechecks its copy and puts the file again, and only then activates.
  const staged = { moveId, direction: 'to-cloud', generation: 1, result: 'open', state: 'staged', recorded: false,
    acknowledged: false, released: false };
  for (let round = 0; round < 2; round++) {
    assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/outcome', { moveId }), { outcome: staged });
    assert.equal((await call(desktop, 'POST', '/v2/hosting/activate', { moveId }, { status: 409 })).error, 'NOT_READY');
  }
  assert.equal(toCloud('status', {}).state.phase, 'frozen');
  assert.deepEqual(await call(desktop, 'PUT', stagePath, encrypted), { stored: true });
  // The final check's R6: a missing staged checkpoint is a repair too, never a transient 503 to retry forever. Activation
  // answers NOT_READY, the outcome stays open and staged, and the exact prepare retry stages the checkpoint again.
  const stagedCheckpoint = (await r2.list()).objects.find((entry) => entry.key.endsWith('/' + offer.payload.checkpoint));
  assert.ok(stagedCheckpoint);
  await r2.delete(stagedCheckpoint.key);
  assert.equal((await call(desktop, 'POST', '/v2/hosting/activate', { moveId }, { status: 409 })).error, 'NOT_READY');
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/outcome', { moveId }), { outcome: staged });
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/prepare', request), { staged: true });
  // Cloud signs last only while the entitlement Sync holds is paid. Refused, the booking stays staged, for a renewal or a
  // stop to end it.
  await instance.update({ ...entitlement, revision: 2, state: 'lapsed' });
  assert.equal((await call(desktop, 'POST', '/v2/hosting/activate', { moveId }, { status: 403 })).error, 'ENTITLEMENT_INACTIVE');
  assert.equal((await instance.outcome({ moveId })).outcome.state, 'staged');
  await instance.update({ ...entitlement, revision: 3 });
  const { receipt } = await call(desktop, 'POST', '/v2/hosting/activate', { moveId });
  assert.equal(verifyHostingReceipt(receipt, membership, { source: desktop.publicKey, destination: hostedKey }).index, 1);
  // A retry, of any step, answers the receipt stored with the move's outcome: signing is randomized, and a new
  // signature would be a different receipt.
  assert.deepEqual((await call(desktop, 'POST', '/v2/hosting/activate', { moveId })).receipt, receipt);
  assert.deepEqual((await call(desktop, 'POST', '/v2/hosting/prepare', request)).receipt, receipt);
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/preflight', { intent, membership, checkpoint }), { ready: true });
  // The first terminal step won: a stop now answers the committed outcome and changes nothing.
  const committed = { moveId, direction: 'to-cloud', generation: 1, result: 'committed', receipt, recorded: false,
    acknowledged: false, released: false };
  assert.deepEqual(await instance.stop({ moveId, direction: 'to-cloud' }), { ok: true, outcome: committed });
  assert.deepEqual(await instance.outcome({ moveId }), { ok: true, outcome: committed });
  // The computer reads it too, with its own transport key (its booking's source pin), and commits.
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/outcome', { moveId }), { outcome: committed });
  assert.equal(toCloud('complete', { receipt }).ok, true);
  assert.deepEqual(await call(phone1, 'GET', blobPath), encrypted);
  assert.deepEqual((await call(recovery, 'GET', '/v2/bootstrap')).membership, membership);
  const pending = seal(w, 'phone1', 1, 1, commands().p[0]);
  assert.equal((await call(phone1, 'POST', '/v2/ops', pending)).seq, 4);
  assert.equal(local((hub) => hub.append(pending)).error, 'HUB_MOVED');
  // An upload goes only into an empty hosting: every move home retires the one it leaves.
  assert.equal((await instance.prepareTransfer({ ...inbound, moveId: uuid4() })).error, 'MOVE_IN_PROGRESS');
});

test('a move home: the computer copies while Cloud serves, signs ready once installed, and the switch retires Cloud', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-home-'));
  let instance = await start(directory);
  t.after(async () => { await instance.close(); await rm(directory, { recursive: true, force: true }); });
  const { provisioned, call: first } = await initialized(instance);
  let call = first;
  const { desktop, phone1, recovery } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const file = fixture('moved home');
  assert.deepEqual(await call(desktop, 'PUT', file.path, file.bytes), { stored: true });
  assert.equal((await call(phone1, 'POST', '/v2/ops', seal(w, 'phone1', 1, 1, commands().p[0]))).seq, 4);
  await instance.update({ ...entitlement, revision: 2, state: 'lapsed' });
  // The computer taking the vault home has its own transport key. desktop is the member the accounts service verified.
  const computer = key('move-home-computer');
  const { local, transfer } = personal(join(directory, 'home.sqlite'), { hubKey: computer });
  const cloudKey = Buffer.from(provisioned.hubPublicKey, 'base64');
  const home = { moveId: uuid4(), direction: 'to-personal', sourcePublicKey: provisioned.hubPublicKey,
    destinationPublicKey: computer.publicKey.toString('base64'), member: desktop.device };
  assert.equal(await instance.refused('/prepare-transfer', { ...home, founder: w.create.device, member: undefined }), 500);
  assert.equal((await instance.prepareTransfer({ ...home, member: recovery.device })).error, 'UNAUTHORIZED');
  assert.equal((await instance.prepareTransfer({ ...home, member: key('not-a-member').device })).error, 'UNAUTHORIZED');
  assert.equal((await instance.prepareTransfer({ ...home, sourcePublicKey: phone1.publicKey.toString('base64') })).error,
    'UNAUTHORIZED');
  const booked = await instance.prepareTransfer(home);
  assert.deepEqual(booked, { ok: true, vault, hubPublicKey: provisioned.hubPublicKey });
  assert.deepEqual(await instance.prepareTransfer(home), booked);
  assert.equal((await instance.prepareTransfer({ ...home, member: phone1.device })).error, 'VAULT_BINDING_CONFLICT');
  // While lapsed only the booking's member writes the export checkpoint, and only of the exact head.
  const exported = snapshotOf(w, 'desktop', 4, 1, 3, { [phone1.device]: 1 },
    [{ command: commands().p[0], device: phone1.device, seq: 4 }], 'worker-home');
  const byPhone = snapshotOf(w, 'phone1', 4, 1, 3, { [phone1.device]: 1 },
    [{ command: commands().p[0], device: phone1.device, seq: 4 }], 'worker-home-phone');
  assert.equal((await call(phone1, 'PUT', '/v2/snapshot', byPhone, { status: 403 })).error, 'ENTITLEMENT_INACTIVE');
  const stale = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'worker-home-stale');
  assert.equal((await call(desktop, 'PUT', '/v2/snapshot', stale, { status: 403 })).error, 'ENTITLEMENT_INACTIVE');
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', exported), { stored: true });
  // The computer receives the copy while Cloud still serves its members.
  const fromCloud = transfer(cloudKey);
  assert.deepEqual(fromCloud('receive', { moveId: home.moveId }), { ok: true });
  assert.equal(fromCloud('stage', { moveId: home.moveId, hash: file.hash, bytes: await call(phone1, 'GET', file.path) }).stored, true);
  assert.equal((await call(phone1, 'GET', '/v2/bootstrap')).head, 4);
  const files = inventory([file]);
  const intentOf = (member, memberKey, more = {}) => authorizeHostingTransfer({ source: cloudKey, destination: computer.publicKey,
    member: member.device, memberKey, moveId: home.moveId, membership, checkpoint: exported, files, ...more });
  const intent = intentOf(desktop, desktop);
  // Only the booking's member pauses Cloud, for the exact head, chain and files.
  assert.equal((await call(phone1, 'POST', '/v2/hosting/pause', { intent: intentOf(phone1, phone1) }, { status: 401 })).error,
    'UNAUTHORIZED');
  assert.equal((await call(desktop, 'POST', '/v2/hosting/pause', { intent: intentOf(desktop, desktop, { files: [] }) },
    { status: 400 })).error, 'BAD_HOSTING_TRANSFER');
  const paused = await call(desktop, 'POST', '/v2/hosting/pause', { intent });
  assert.equal(paused.paused, true);
  assert.ok(paused.deadline > Date.now() + 14 * 60_000 && paused.deadline <= Date.now() + 15 * 60_000);
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/pause', { intent }), paused);
  // Paused: no writes, reads go on. Nothing of Cloud's is signed yet.
  const later = seal(w, 'phone1', 1, 2, commands().p[1]);
  assert.equal((await call(phone1, 'POST', '/v2/ops', later, { status: 409 })).error, 'MOVE_IN_PROGRESS');
  assert.equal((await call(desktop, 'DELETE', file.path, undefined, { status: 409 })).error, 'MOVE_IN_PROGRESS');
  assert.deepEqual(await call(phone1, 'GET', file.path), file.bytes);
  assert.equal((await call(desktop, 'GET', '/v2/hosting/status')).deadline, paused.deadline);
  assert.deepEqual(await instance.outcome({ moveId: home.moveId }), { ok: true, outcome: { moveId: home.moveId,
    direction: 'to-personal', generation: 1, result: 'open', state: 'paused', deadline: paused.deadline,
    recorded: false, acknowledged: false, released: false } });
  await instance.close();
  instance = await start(directory);
  call = api(instance, provisioned.hubPublicKey);
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/pause', { intent }), paused);
  // The computer installs and verifies the copy, closed to writes, and only then signs ready.
  const { ready } = fromCloud('ready', { intent, membership, checkpoint: exported });
  assert.deepEqual(Object.keys(ready).sort(), ['destinationSignature', 'memberSignature', 'payload']);
  assert.deepEqual(fromCloud('ready', { intent, membership, checkpoint: exported }).ready, ready);
  assert.equal(local((hub) => hub.append(later)).error, 'MOVE_IN_PROGRESS');
  // The switch is the computer's alone: signed with the destination pin of its booking, not with the member's key.
  assert.equal((await moveCall(instance, desktop, '/v2/hosting/switch', { ready }, { status: 401 })).error, 'UNAUTHORIZED');
  const tampered = { ...ready, destinationSignature: ready.memberSignature };
  assert.equal((await moveCall(instance, computer, '/v2/hosting/switch', { ready: tampered }, { status: 400 })).error,
    'BAD_HOSTING_TRANSFER');
  const { receipt } = await moveCall(instance, computer, '/v2/hosting/switch', { ready });
  // The receipt is the host.transfer receipt it always was: only the order of its signatures changed, Cloud's last.
  assert.deepEqual(Object.keys(receipt).sort(), ['destinationSignature', 'memberSignature', 'payload', 'sourceSignature']);
  assert.equal(receipt.destinationSignature, ready.destinationSignature);
  assert.equal(verifyHostingReceipt(receipt, membership, { source: cloudKey, destination: computer.publicKey }).index, 1);
  assert.deepEqual(await moveCall(instance, computer, '/v2/hosting/switch', { ready }), { receipt });
  // The switch retired Cloud's copy in its own transaction: it never serves again.
  assert.equal((await instance.fetch(scoped('/v2/hello'))).status, 404);
  const read = makeRequest(phone1, 'GET', scoped('/v2/bootstrap'));
  assert.equal((await instance.fetch(scoped('/v2/bootstrap'), read.init)).status, 404);
  assert.equal((await instance.provision()).error, 'VAULT_RETIRED');
  const committed = { moveId: home.moveId, direction: 'to-personal', generation: 1, result: 'committed', receipt,
    recorded: false, acknowledged: false, released: false };
  assert.deepEqual(await instance.outcome({ moveId: home.moveId }), { ok: true, outcome: committed });
  assert.deepEqual(await instance.stop({ moveId: home.moveId, direction: 'to-personal' }), { ok: true, outcome: committed });
  // The accounts service's retirement of the copy the vault left is the switch's own, retried.
  assert.equal((await instance.retire({ reason: 'moved', moveId: uuid4() })).error, 'VAULT_NOT_MOVED');
  assert.deepEqual(await instance.retire({ reason: 'moved', moveId: home.moveId }), { ok: true });
  assert.deepEqual(await instance.retire({ reason: 'moved', moveId: home.moveId }), { ok: true });
  // The computer opens the installed vault on the receipt of its exact ready, and is the Hub.
  assert.equal(fromCloud('open', { receipt: { ...receipt, sourceSignature: receipt.memberSignature } }).error, 'BAD_HOSTING_TRANSFER');
  assert.equal(fromCloud('open', { receipt }).ok, true);
  assert.equal(fromCloud('open', { receipt }).ok, true);
  assert.equal(local((hub) => hub.append(later)).seq, 5);
  assert.deepEqual(local((hub) => hub.bootstrap(recovery.device)).snapshot, exported);
});

test('a registered inbound preflight rejects a three-device copy on the two-seat plan', async (t) => {
  const instance = await start();
  t.after(instance.close);
  const { desktop } = w.k;
  const moveId = uuid4();
  const registration = { moveId, direction: 'to-cloud', sourcePublicKey: desktop.publicKey.toString('base64') };
  const pin = await instance.prepareTransfer(registration);
  const hostedKey = Buffer.from(pin.hubPublicKey, 'base64');
  const call = api(instance, pin.hubPublicKey);
  const membership = [w.create, w.addRecovery, w.addPhone1, w.addPhone2];
  const checkpoint = snapshotOf(w, 'desktop', 4, 1, 4, {}, [], 'over-cap-transfer');
  const intent = authorizeHostingTransfer({ source: desktop.publicKey, destination: hostedKey,
    member: desktop.device, memberKey: desktop, moveId, membership, checkpoint, files: [] });
  assert.equal((await call(desktop, 'POST', '/v2/hosting/preflight', { intent, membership, checkpoint }, { status: 403 })).error, 'DEVICE_LIMIT');
  const offer = offerHostingTransfer(intent, desktop, membership, { destination: hostedKey });
  assert.equal((await call(desktop, 'POST', '/v2/hosting/prepare', { offer, membership, checkpoint }, { status: 403 })).error, 'DEVICE_LIMIT');
  assert.equal((await instance.ack({ moveId })).error, 'NOT_READY');
  const bucket = await instance.mf.getR2Bucket('FILES', 'crescent-sync');
  assert.equal((await bucket.list()).objects.length, 0);
  await instance.update({ ...entitlement, revision: 2, plan: 'cloud-plus' });
  assert.equal((await call(desktop, 'POST', '/v2/hosting/prepare', { offer, membership, checkpoint })).staged, true);
  const { receipt } = await call(desktop, 'POST', '/v2/hosting/activate', { moveId });
  assert.deepEqual((await instance.outcome({ moveId })).outcome.receipt, receipt);
  assert.deepEqual(await instance.ack({ moveId }), { ok: true });
});

test('a stop ends an upload with a signed refusal of the whole booking, reclaims what was staged, and fences the move', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-stop-upload-'));
  const instance = await start(directory, origin, quickCollection);
  t.after(async () => { await instance.close(); await rm(directory, { recursive: true, force: true }); });
  const { desktop, phone1 } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  let checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'worker-stop-upload');
  const file = fixture('staged, then reclaimed');
  const { local, transfer } = personal(join(directory, 'personal.sqlite'));
  local((hub) => {
    assert.equal(hub.createVault(w.create).ok, true);
    assert.equal(hub.appendMember(w.addRecovery).ok, true);
    assert.equal(hub.appendMember(w.addPhone1).ok, true);
    assert.equal(hub.putSnapshot(checkpoint).stored, true);
    assert.equal(hub.putBlob(desktop.device, file.hash, file.bytes.toString('base64')).stored, true);
  });
  const sourcePublicKey = desktop.publicKey.toString('base64');
  // A stop that comes before its booking fences the move: the booking is refused when it arrives. Nothing was handed to
  // a computer, so no evidence is kept and nobody has to acknowledge it.
  const early = { moveId: uuid4(), direction: 'to-cloud' };
  const fenced = { moveId: early.moveId, direction: 'to-cloud', generation: 1, result: 'refused', refusal: null,
    reason: 'kept', recorded: false, acknowledged: true, released: false };
  assert.deepEqual(await instance.stop(early), { ok: true, outcome: fenced });
  assert.deepEqual(await instance.stop({ ...early, reason: 'other' }), { ok: true, outcome: fenced });
  assert.equal((await instance.stop({ ...early, direction: 'to-personal' })).error, 'NOT_FOUND');
  assert.equal((await instance.stop({ ...early, accountId: 'account-2' })).error, 'NOT_FOUND');
  assert.equal(await instance.refused('/stop', { ...early, reason: 'Not A Reason' }), 500);
  assert.equal((await instance.prepareTransfer({ ...early, sourcePublicKey })).error, 'MOVE_CANCELLED');
  assert.deepEqual(await instance.outcome(early), { ok: true, outcome: fenced });
  assert.equal((await instance.outcome({ ...early, accountId: 'account-2' })).error, 'NOT_FOUND');

  const booking = { moveId: uuid4(), direction: 'to-cloud', sourcePublicKey };
  const pin = await instance.prepareTransfer(booking);
  const hostedKey = Buffer.from(pin.hubPublicKey, 'base64');
  const toCloud = transfer(hostedKey);
  const call = api(instance, pin.hubPublicKey);
  const intentFor = (moveId) => authorizeHostingTransfer({ source: desktop.publicKey, destination: hostedKey,
    member: desktop.device, memberKey: desktop, moveId, membership, checkpoint, files: inventory([file]) });
  const intent = intentFor(booking.moveId);
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/preflight', { intent, membership, checkpoint }), { ready: true });
  const { offer } = toCloud('freeze', { intent });
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/prepare', { offer, membership, checkpoint }), { staged: true });
  const stagePath = '/v2/hosting/' + booking.moveId + '/blob/' + file.hash;
  assert.deepEqual(await call(desktop, 'PUT', stagePath, file.bytes), { stored: true });
  const bucket = await instance.mf.getR2Bucket('FILES', 'crescent-sync');
  assert.equal((await bucket.list()).objects.length, 2);
  const pending = seal(w, 'phone1', 1, 1, commands().p[0]);
  assert.equal(local((hub) => hub.append(pending)).error, 'MOVE_IN_PROGRESS');
  // The stop wins: the booking's terminal refusal, signed by this hosting's key over the whole booking.
  const stopped = await instance.stop({ moveId: booking.moveId, direction: 'to-cloud' });
  const { refusal } = stopped.outcome;
  assert.deepEqual(stopped, { ok: true, outcome: { moveId: booking.moveId, direction: 'to-cloud', generation: 1,
    result: 'refused', refusal, reason: 'kept', recorded: false, acknowledged: false, released: false } });
  assert.deepEqual(Object.keys(refusal.payload).sort(), ['authority', 'direction', 'moveId', 'type', 'v', 'vault']);
  verifyHostingRefusal(refusal, { vault, moveId: booking.moveId, direction: 'to-cloud', authority: hostedKey });
  assert.deepEqual(await instance.stop({ moveId: booking.moveId, direction: 'to-cloud', reason: 'other' }), stopped);
  // What was staged goes, from R2 too.
  await settle(async () => (await bucket.list()).objects.length === 0);
  // Every step of the move is answered that it was cancelled.
  assert.equal((await call(desktop, 'POST', '/v2/hosting/prepare', { offer, membership, checkpoint }, { status: 409 })).error,
    'MOVE_CANCELLED');
  assert.equal((await call(desktop, 'PUT', stagePath, file.bytes, { status: 409 })).error, 'MOVE_CANCELLED');
  assert.equal((await call(desktop, 'POST', '/v2/hosting/activate', { moveId: booking.moveId }, { status: 409 })).error,
    'MOVE_CANCELLED');
  assert.equal((await call(desktop, 'POST', '/v2/hosting/preflight', { intent, membership, checkpoint }, { status: 409 })).error,
    'MOVE_CANCELLED');
  // The computer reads the outcome with its own transport key, and resumes on that refusal and on nothing else.
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/outcome', { moveId: booking.moveId }), { outcome: stopped.outcome });
  assert.equal((await moveCall(instance, phone1, '/v2/hosting/outcome', { moveId: booking.moveId }, { status: 401 })).error,
    'UNAUTHORIZED');
  assert.equal((await moveCall(instance, desktop, '/v2/hosting/outcome', { moveId: early.moveId }, { status: 404 })).error,
    'NOT_FOUND');
  const forged = refuseHostingTransfer({ vault, moveId: booking.moveId, direction: 'to-cloud' }, key('not-the-hosting'));
  assert.equal(toCloud('abort', { refusal: forged }).error, 'BAD_HOSTING_TRANSFER');
  assert.equal(local((hub) => hub.append(pending)).error, 'MOVE_IN_PROGRESS');
  assert.deepEqual(toCloud('abort', { refusal }), { ok: true });
  assert.deepEqual(toCloud('abort', { refusal }), { ok: true });
  assert.equal(toCloud('freeze', { intent }).error, 'MOVE_CANCELLED');
  assert.equal(local((hub) => hub.append(pending)).seq, 4);
  // The computer acknowledges first, then the accounts service records it: the evidence goes once both have.
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/acknowledge', { moveId: booking.moveId }), {});
  assert.deepEqual((await instance.outcome({ moveId: booking.moveId })).outcome.refusal, refusal);
  assert.deepEqual(await instance.ack({ moveId: booking.moveId }), { ok: true });
  const released = { ...stopped.outcome, refusal: null, recorded: true, acknowledged: true, released: true };
  assert.deepEqual(await instance.outcome({ moveId: booking.moveId }), { ok: true, outcome: released });
  assert.deepEqual(await instance.stop({ moveId: booking.moveId, direction: 'to-cloud' }), { ok: true, outcome: released });
  assert.equal((await instance.prepareTransfer(booking)).error, 'MOVE_CANCELLED');

  // The next upload goes into the hosting the stop emptied, and its activation commits before any stop.
  checkpoint = snapshotOf(w, 'desktop', 4, 1, 3, { [phone1.device]: 1 },
    [{ command: commands().p[0], device: phone1.device, seq: 4 }], 'worker-stop-upload-next');
  assert.equal(local((hub) => hub.putSnapshot(checkpoint)).stored, true);
  const next = { moveId: uuid4(), direction: 'to-cloud', sourcePublicKey };
  assert.deepEqual(await instance.prepareTransfer(next), pin);
  const nextIntent = intentFor(next.moveId);
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/preflight', { intent: nextIntent, membership, checkpoint }), { ready: true });
  const nextOffer = toCloud('freeze', { intent: nextIntent }).offer;
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/prepare', { offer: nextOffer, membership, checkpoint }), { staged: true });
  assert.deepEqual(await call(desktop, 'PUT', '/v2/hosting/' + next.moveId + '/blob/' + file.hash, file.bytes), { stored: true });
  const { receipt } = await call(desktop, 'POST', '/v2/hosting/activate', { moveId: next.moveId });
  const after = await instance.stop({ moveId: next.moveId, direction: 'to-cloud' });
  assert.deepEqual({ result: after.outcome.result, receipt: after.outcome.receipt }, { result: 'committed', receipt });
  assert.equal(toCloud('complete', { receipt }).ok, true);
  assert.equal((await call(phone1, 'GET', '/v2/bootstrap')).head, 4);
  assert.deepEqual(await call(phone1, 'GET', file.path), file.bytes);
});

test('a stop racing an activation, or an offer that never arrived: the first terminal transaction wins', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-stop-race-'));
  const instance = await start(directory);
  t.after(async () => { await instance.close(); await rm(directory, { recursive: true, force: true }); });
  const { desktop } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'worker-stop-race');
  const sourcePublicKey = desktop.publicKey.toString('base64');
  const { local, transfer } = personal(join(directory, 'personal.sqlite'));
  local((hub) => {
    assert.equal(hub.createVault(w.create).ok, true);
    assert.equal(hub.appendMember(w.addRecovery).ok, true);
    assert.equal(hub.appendMember(w.addPhone1).ok, true);
    assert.equal(hub.putSnapshot(checkpoint).stored, true);
  });
  const booked = async () => {
    const booking = { moveId: uuid4(), direction: 'to-cloud', sourcePublicKey };
    const pin = await instance.prepareTransfer(booking);
    const hostedKey = Buffer.from(pin.hubPublicKey, 'base64');
    const intent = authorizeHostingTransfer({ source: desktop.publicKey, destination: hostedKey, member: desktop.device,
      memberKey: desktop, moveId: booking.moveId, membership, checkpoint, files: [] });
    return { booking, hostedKey, intent, call: api(instance, pin.hubPublicKey), toCloud: transfer(hostedKey) };
  };
  // The computer froze for the upload and went offline before its offer reached Cloud. The person stops the upload: the
  // booking has no offer, and its refusal covers the whole booking, so the frozen source resumes on it.
  const offline = await booked();
  const { offer: undelivered } = offline.toCloud('freeze', { intent: offline.intent });
  const pending = seal(w, 'phone1', 1, 1, commands().p[0]);
  assert.equal(local((hub) => hub.append(pending)).error, 'MOVE_IN_PROGRESS');
  const { outcome } = await instance.stop({ moveId: offline.booking.moveId, direction: 'to-cloud' });
  verifyHostingRefusal(outcome.refusal, { vault, moveId: offline.booking.moveId, direction: 'to-cloud', authority: offline.hostedKey });
  // Its offer arrives late: cancelled.
  assert.equal((await offline.call(desktop, 'POST', '/v2/hosting/prepare', { offer: undelivered, membership, checkpoint },
    { status: 409 })).error, 'MOVE_CANCELLED');
  assert.deepEqual((await moveCall(instance, desktop, '/v2/hosting/outcome', { moveId: offline.booking.moveId })).outcome, outcome);
  assert.deepEqual(offline.toCloud('abort', { refusal: outcome.refusal }), { ok: true });
  assert.equal(local((hub) => hub.append(pending)).seq, 4);
  const resumed = snapshotOf(w, 'desktop', 4, 1, 3, { [w.k.phone1.device]: 1 },
    [{ command: commands().p[0], device: w.k.phone1.device, seq: 4 }], 'worker-stop-race-resumed');
  assert.equal(local((hub) => hub.putSnapshot(resumed)).stored, true);
  const stage = async () => {
    const run = await booked();
    const intent = authorizeHostingTransfer({ source: desktop.publicKey, destination: run.hostedKey, member: desktop.device,
      memberKey: desktop, moveId: run.booking.moveId, membership, checkpoint: resumed, files: [] });
    const { offer } = run.toCloud('freeze', { intent });
    assert.deepEqual(await run.call(desktop, 'POST', '/v2/hosting/prepare', { offer, membership, checkpoint: resumed }),
      { staged: true });
    return run;
  };
  // A stop that commits first: the activation that follows is answered that the move was cancelled.
  const stopFirst = await stage();
  const first = await instance.stop({ moveId: stopFirst.booking.moveId, direction: 'to-cloud' });
  assert.equal(first.outcome.result, 'refused');
  assert.equal((await stopFirst.call(desktop, 'POST', '/v2/hosting/activate', { moveId: stopFirst.booking.moveId },
    { status: 409 })).error, 'MOVE_CANCELLED');
  assert.deepEqual(stopFirst.toCloud('abort', { refusal: first.outcome.refusal }), { ok: true });
  // Sent together: whichever commits first, both answer that one outcome.
  const together = await stage();
  const target = scoped('/v2/hosting/activate');
  const [stopped, response] = await Promise.all([
    instance.stop({ moveId: together.booking.moveId, direction: 'to-cloud' }),
    instance.fetch(target, makeRequest(desktop, 'POST', target, { moveId: together.booking.moveId }).init),
  ]);
  const answer = await response.json();
  if (stopped.outcome.result === 'committed') {
    assert.equal(response.status, 200);
    assert.deepEqual(stopped.outcome.receipt, answer.receipt);
    assert.equal(together.toCloud('complete', { receipt: answer.receipt }).ok, true);
  } else {
    assert.deepEqual({ status: response.status, error: answer.error }, { status: 409, error: 'MOVE_CANCELLED' });
    assert.equal(stopped.outcome.result, 'refused');
    assert.deepEqual(together.toCloud('abort', { refusal: stopped.outcome.refusal }), { ok: true });
  }
  assert.deepEqual((await instance.outcome({ moveId: together.booking.moveId })).outcome, stopped.outcome);
});

test('a move home stopped before its switch: Cloud serves again, the switch is refused, and the computer drops its copy', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-stop-home-'));
  let instance = await start(directory, origin, quickPause);
  t.after(async () => { await instance.close(); await rm(directory, { recursive: true, force: true }); });
  const { provisioned, call: first } = await initialized(instance);
  let call = first;
  const { desktop, phone1 } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const computer = key('stopped-home-computer');
  const cloudKey = Buffer.from(provisioned.hubPublicKey, 'base64');
  const file = fixture('kept in Crescent Cloud');
  assert.deepEqual(await call(desktop, 'PUT', file.path, file.bytes), { stored: true });
  let checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'worker-stop-home');
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', checkpoint), { stored: true });
  let homes = 0;
  // Books a move home and copies the vault to a new Hub on the computer; pauses Cloud unless asked not to.
  const homeFor = async ({ pause = true } = {}) => {
    const home = { moveId: uuid4(), direction: 'to-personal', sourcePublicKey: provisioned.hubPublicKey,
      destinationPublicKey: computer.publicKey.toString('base64'), member: desktop.device };
    assert.equal((await instance.prepareTransfer(home)).ok, true);
    const { local, transfer } = personal(join(directory, 'home-' + homes++ + '.sqlite'), { hubKey: computer });
    const fromCloud = transfer(cloudKey);
    assert.deepEqual(fromCloud('receive', { moveId: home.moveId }), { ok: true });
    assert.equal(fromCloud('stage', { moveId: home.moveId, hash: file.hash, bytes: file.bytes }).stored, true);
    const intent = authorizeHostingTransfer({ source: cloudKey, destination: computer.publicKey, member: desktop.device,
      memberKey: desktop, moveId: home.moveId, membership, checkpoint, files: inventory([file]) });
    if (pause) assert.equal((await call(desktop, 'POST', '/v2/hosting/pause', { intent })).paused, true);
    return { home, local, fromCloud, intent };
  };
  const nextCheckpoint = async (head, label) => {
    const entries = commands().p.slice(0, head - 3).map((command, i) => ({ command, device: phone1.device, seq: i + 4 }));
    checkpoint = snapshotOf(w, 'desktop', head, 1, 3, { [phone1.device]: head - 3 }, entries, label);
    assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', checkpoint), { stored: true });
  };

  // The person keeps Crescent Cloud while it is paused, after the computer signed ready.
  const kept = await homeFor();
  const { ready } = kept.fromCloud('ready', { intent: kept.intent, membership, checkpoint });
  const write = (seq) => seal(w, 'phone1', 1, seq - 3, commands().p[seq - 4]);
  assert.equal((await call(phone1, 'POST', '/v2/ops', write(4), { status: 409 })).error, 'MOVE_IN_PROGRESS');
  const stopped = await instance.stop({ moveId: kept.home.moveId, direction: 'to-personal' });
  const { refusal } = stopped.outcome;
  assert.equal(stopped.outcome.result, 'refused');
  verifyHostingRefusal(refusal, { vault, moveId: kept.home.moveId, direction: 'to-personal', authority: cloudKey });
  // Cloud serves again at once.
  assert.equal((await call(phone1, 'POST', '/v2/ops', write(4))).seq, 4);
  // The switch comes late and is refused with that refusal: the first terminal transaction won.
  assert.deepEqual(await moveCall(instance, computer, '/v2/hosting/switch', { ready }, { status: 409 }),
    { error: 'MOVE_CANCELLED', refusal });
  // The computer deletes its installed copy only on that refusal, signed by the source its booking named.
  const forged = refuseHostingTransfer({ vault, moveId: kept.home.moveId, direction: 'to-personal' }, key('forger'));
  assert.equal(kept.fromCloud('discard', { moveId: kept.home.moveId, refusal: forged }).error, 'BAD_HOSTING_TRANSFER');
  assert.equal(kept.fromCloud('discard', { moveId: kept.home.moveId }).error, 'BAD_HOSTING_TRANSFER');
  assert.deepEqual(kept.fromCloud('discard', { moveId: kept.home.moveId, refusal }), { ok: true });
  assert.deepEqual(kept.fromCloud('discard', { moveId: kept.home.moveId, refusal }), { ok: true });

  // Stopped before it paused: the pause is refused, and the computer drops what it received.
  await nextCheckpoint(4, 'worker-stop-home-4');
  const early = await homeFor({ pause: false });
  assert.equal((await instance.stop({ moveId: early.home.moveId, direction: 'to-personal' })).outcome.result, 'refused');
  assert.equal((await call(desktop, 'POST', '/v2/hosting/pause', { intent: early.intent }, { status: 409 })).error,
    'MOVE_CANCELLED');
  assert.deepEqual(early.fromCloud('discard', { moveId: early.home.moveId }), { ok: true });

  // No switch within PAUSE_MS (1.5 s in this Worker): the alarm closes the attempt by itself, and Cloud serves again.
  const stalled = await homeFor();
  const { ready: late } = stalled.fromCloud('ready', { intent: stalled.intent, membership, checkpoint });
  await new Promise((resolve) => setTimeout(resolve, 4_000));
  await instance.close();
  await vaultDatabase(directory, (db) => assert.deepEqual(
    { ...db.prepare('SELECT result, reason FROM hosted_outcome WHERE move_id = ?').get(stalled.home.moveId) },
    { result: 'refused', reason: 'stalled' }));
  instance = await start(directory, origin, quickPause);
  call = api(instance, provisioned.hubPublicKey);
  assert.equal((await call(phone1, 'POST', '/v2/ops', write(5))).seq, 5);
  const refused = await moveCall(instance, computer, '/v2/hosting/switch', { ready: late }, { status: 409 });
  assert.equal(refused.error, 'MOVE_CANCELLED');
  verifyHostingRefusal(refused.refusal, { vault, moveId: stalled.home.moveId, direction: 'to-personal', authority: cloudKey });
  assert.deepEqual(stalled.fromCloud('discard', { moveId: stalled.home.moveId, refusal: refused.refusal }), { ok: true });

  // Paused, then the Worker stops past the deadline: the deadline was kept, and the first call after it closes the pause.
  await nextCheckpoint(5, 'worker-stop-home-5');
  const restarted = await homeFor();
  await instance.close();
  await new Promise((resolve) => setTimeout(resolve, 2_000));
  instance = await start(directory, origin, quickPause);
  call = api(instance, provisioned.hubPublicKey);
  const closed = await moveCall(instance, computer, '/v2/hosting/outcome', { moveId: restarted.home.moveId });
  assert.deepEqual({ result: closed.outcome.result, reason: closed.outcome.reason }, { result: 'refused', reason: 'stalled' });
  assert.equal((await call(phone1, 'POST', '/v2/ops', write(6))).seq, 6);
  assert.deepEqual(restarted.fromCloud('discard', { moveId: restarted.home.moveId }), { ok: true });
});

test('a Recovery Kit is the one member a lapsed vault adds: by the member taking it home, after its checkpoint', async (t) => {
  const instance = await start();
  t.after(instance.close);
  const { provisioned, call } = await initialized(instance);
  const { desktop, phone1, recovery } = w.k;
  // The vault's Kit was revoked: no transfer can be made until it has one (every transfer needs an active Kit).
  const remaining = [desktop, phone1];
  const revokeKit = revokeRecord({ vault, prev: w.addPhone1, index: 4, newEpoch: 2, signerKey: desktop, device: recovery.device,
    remaining, newVaultKey: w.K[2] });
  assert.equal((await call(desktop, 'POST', '/v2/members', revokeKit)).epoch, 2);
  await instance.update({ ...entitlement, revision: 2, state: 'lapsed' });
  const kit = key('repair-kit');
  const repair = addRecord({ vault, prev: revokeKit, index: 5, epoch: 2, signerKey: desktop, publicKey: kit.publicKey,
    role: 'recovery', vaultKey: w.K[2] });
  // No move home booked: nothing is added while lapsed.
  assert.equal((await call(desktop, 'POST', '/v2/members', repair, { status: 403 })).error, 'ENTITLEMENT_INACTIVE');
  const home = { moveId: uuid4(), direction: 'to-personal', sourcePublicKey: provisioned.hubPublicKey,
    destinationPublicKey: key('repair-computer').publicKey.toString('base64'), member: desktop.device };
  assert.equal((await instance.prepareTransfer(home)).ok, true);
  // Only the booking's member repairs, and only with a Kit: no ordinary seat.
  const byPhone = addRecord({ vault, prev: revokeKit, index: 5, epoch: 2, signerKey: phone1, publicKey: kit.publicKey,
    role: 'recovery', vaultKey: w.K[2] });
  assert.equal((await call(phone1, 'POST', '/v2/members', byPhone, { status: 403 })).error, 'ENTITLEMENT_INACTIVE');
  const seat = addRecord({ vault, prev: revokeKit, index: 5, epoch: 2, signerKey: desktop, publicKey: key('repair-seat').publicKey,
    role: 'member', vaultKey: w.K[2] });
  assert.equal((await call(desktop, 'POST', '/v2/members', seat, { status: 403 })).error, 'ENTITLEMENT_INACTIVE');
  // After the rotation an add needs a checkpoint of the current epoch first: the member writes it, as its export.
  assert.equal((await call(desktop, 'POST', '/v2/members', repair, { status: 409 })).error, 'SNAPSHOT_REQUIRED');
  const rotated = snapshotOf(w, 'desktop', 4, 2, 4, {}, [], 'repair-epoch-2');
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', rotated), { stored: true });
  assert.equal((await call(desktop, 'POST', '/v2/members', repair)).seq, 5);
  assert.equal((await call(desktop, 'POST', '/v2/members', repair)).duplicate, true);
  // The vault has its Kit: no second one, and the repair is over.
  const second = addRecord({ vault, prev: repair, index: 6, epoch: 2, signerKey: desktop, publicKey: key('second-kit').publicKey,
    role: 'recovery', vaultKey: w.K[2] });
  assert.equal((await call(desktop, 'POST', '/v2/members', second, { status: 403 })).error, 'ENTITLEMENT_INACTIVE');
  // And the move can go: its checkpoint holds the Kit.
  const exported = snapshotOf(w, 'desktop', 5, 2, 5, {}, [], 'repair-export');
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', exported), { stored: true });
  const cloudKey = Buffer.from(provisioned.hubPublicKey, 'base64');
  const intent = authorizeHostingTransfer({ source: cloudKey, destination: key('repair-computer').publicKey, member: desktop.device,
    memberKey: desktop, moveId: home.moveId, membership: [w.create, w.addRecovery, w.addPhone1, revokeKit, repair],
    checkpoint: exported, files: [] });
  assert.equal((await call(desktop, 'POST', '/v2/hosting/pause', { intent })).paused, true);
});

test('while lapsed, no ordinary member is added, even within the seats', async (t) => {
  const instance = await start();
  t.after(instance.close);
  const { call } = await initialized(instance);
  const { desktop, phone1, phone2 } = w.k;
  assert.deepEqual(await instance.update({ ...entitlement, revision: 2, plan: 'cloud-plus', state: 'lapsed' }),
    { ok: true, applied: true });
  assert.equal((await call(phone1, 'POST', '/v2/members', w.addPhone2, { status: 403 })).error, 'ENTITLEMENT_INACTIVE');
  const bootstrap = scoped('/v2/bootstrap');
  assert.equal((await instance.fetch(bootstrap, makeRequest(phone2, 'GET', bootstrap).init)).status, 401);
  // A Recovery Kit is no ordinary seat, and is not added either without a move home to repair.
  const recoveryAdd = addRecord({ vault, prev: w.addPhone1, index: 4, epoch: 1, signerKey: desktop,
    publicKey: key('lapsed-recovery').publicKey, role: 'recovery', vaultKey: w.K[1] });
  assert.equal((await call(desktop, 'POST', '/v2/members', recoveryAdd, { status: 403 })).error, 'ENTITLEMENT_INACTIVE');
  // Revocations stay open while lapsed.
  assert.equal((await call(desktop, 'POST', '/v2/members', w.revokeAfterPhone1)).epoch, 2);
  // Paid again, the seat is added.
  await instance.update({ ...entitlement, revision: 3, plan: 'cloud-plus' });
  const snapshot = snapshotOf(w, 'desktop', 4, 2, 4, {}, [], 'lapsed-paid-again');
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', snapshot), { stored: true });
  assert.equal((await call(desktop, 'POST', '/v2/members', w.addPhone2AfterRevoke)).seq, 5);
});

test('the private placement claim pins the newest verified personal authority without provisioning it', async (t) => {

  const instance = await start();
  t.after(instance.close);
  const { desktop, phone1 } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const lastMoveId = uuid4();
  const installation = uuid4();
  const move = makeHubMove({ key: desktop, vault, index: 1, prev: ZERO_HASH, toPublicKey: phone1.publicKey,
    membershipIndex: 3, membershipHead: recordHash(w.addPhone1), upTo: 3, epoch: 1, moveId: lastMoveId });
  const challenge = Buffer.concat([Buffer.from('crescent/v2/hosted-claim\0'), Buffer.from(encode({ account: accountId, installation, vault }))]);
  const proof = sign(phone1.privateKey, phone1.publicKey, challenge).toString('base64');
  const input = { sourcePublicKey: phone1.publicKey.toString('base64'), record: w.create, membership, moves: [move],
    proof, installation, lastMoveId };
  assert.deepEqual(await instance.verifyPlacementClaim(input), { ok: true, founder: desktop.device });
  assert.equal((await instance.verifyPlacementClaim({ ...input, lastMoveId: uuid4() })).error, 'UNAUTHORIZED');
  assert.equal((await instance.verifyPlacementClaim({ ...input, accountId: 'other-account' })).error, 'UNAUTHORIZED');
  assert.equal((await instance.verifyPlacementClaim({ ...input, moves: [{ ...move, index: 2 }] })).error, 'UNAUTHORIZED');
  assert.equal((await instance.verifyPlacementClaim({ ...input, sourcePublicKey: desktop.publicKey.toString('base64') })).error, 'UNAUTHORIZED');
  assert.equal((await instance.fetch(scoped('/v2/hello'))).status, 404);
});

test('an active ordinary member can authorize a different personal installation after lapse', async (t) => {
  const instance = await start();
  t.after(instance.close);
  const { provisioned, call } = await initialized(instance);
  const { desktop, phone1, recovery } = w.k;
  const moveId = uuid4();
  const installation = uuid4();
  const sourcePublicKey = provisioned.hubPublicKey;
  const destinationPublicKey = phone1.publicKey.toString('base64');
  const inputFor = (author) => {
    const device = author.device;
    const challenge = Buffer.concat([Buffer.from('crescent/v2/hosted-move\0'), Buffer.from(encode({
      account: accountId, destination: destinationPublicKey, device, installation, moveId, source: sourcePublicKey, vault,
    }))]);
    return { sourcePublicKey, destinationPublicKey, moveId, installation, device,
      proof: sign(author.privateKey, author.publicKey, challenge).toString('base64') };
  };
  const alternate = inputFor(phone1);
  await instance.update({ ...entitlement, revision: 2, state: 'lapsed' });
  assert.deepEqual(await instance.verifyMoveMember(alternate), { ok: true });
  assert.equal((await instance.verifyMoveMember({ ...alternate, installation: uuid4() })).error, 'UNAUTHORIZED');
  assert.equal((await instance.verifyMoveMember({ ...alternate, moveId: uuid4() })).error, 'UNAUTHORIZED');
  assert.equal((await instance.verifyMoveMember({ ...alternate, destinationPublicKey: desktop.publicKey.toString('base64') })).error,
    'UNAUTHORIZED');
  assert.equal((await instance.verifyMoveMember(inputFor(recovery))).error, 'UNAUTHORIZED');
  await call(desktop, 'POST', '/v2/members', w.revokeAfterPhone1);
  assert.equal((await instance.verifyMoveMember(alternate)).error, 'UNAUTHORIZED');
});

test('first hosted bootstrap restores 4 Profiles, 16 Spaces and 11,216 pinned tabs with their folders, icons and theme records', async (t) => {
  const service = await start();
  t.after(service.close);
  const { call } = await initialized(service);
  const owner = w.k.desktop;
  const edits = [];
  const ids = [];
  for (let p = 0; p < 4; p++) {
    const profileId = 'profile-' + p;
    edits.push(cmd(profileId, [profile(profileId)], 'import'));
    for (let s = 0; s < 4; s++) {
      const id = profileId + '-space-' + s;
      const parent = id + '-folder';
      ids.push(id);
      edits.push(cmd('space-' + id, [space(id, profileId), folder(parent, id, 'Reading'),
        { op: 'node.setMeta', id, meta: { name: 'Space ' + s, icon: '📚' } }], 'import'));
      for (let offset = 0; offset < 701; offset += 100) {
        const pins = [];
        for (let i = offset; i < Math.min(offset + 100, 701); i++) {
          const pinId = id + '-pin-' + i;
          pins.push(pin(pinId, parent, 'https://example.invalid/' + pinId, 'Pin ' + i, i.toString(36) + 'i'));
        }
        edits.push(cmd(id + '-import-' + offset, pins, 'import'));
      }
    }
  }
  const appearance = themePutCommand('reading', { colors: '# synthetic theme', light: true });
  edits.push({...cmd('theme-change', appearance.ops), actor: appearance.actor});
  const envelopes = edits.map((edit, i) => seal(w, 'desktop', 1, i + 1, edit, i + 3));
  for (let i = 0; i < envelopes.length; i += 8) {
    const group = envelopes.slice(i, i + 8);
    const result = await call(owner, 'POST', '/v2/ops/batch', {envelopes: group});
    assert.equal(result.receipts.length, group.length);
    assert.equal(result.error, undefined);
  }
  const head = edits.length + 3;
  const checkpoint = snapshotOf(w, 'desktop', head, 1, 3, {[owner.device]: edits.length},
    edits.map((command, i) => ({command,seq: i + 4,device: owner.device})), 'heavy-hosted');
  assert.equal((await call(owner, 'PUT', '/v2/snapshot', checkpoint)).stored, true);
  const restored = await call(w.k.phone1, 'GET', '/v2/bootstrap');
  assert.equal(restored.head, head);
  const {nodes,collections} = openSnapshot({vaultKey: w.K[1], snapshot: restored.snapshot});
  assert.equal(nodes.filter(n => n.type === 'profile').length, 4);
  assert.equal(nodes.filter(n => n.type === 'pin').length, 11216);
  for (const id of ids) {
    assert.equal(nodes.find(n => n.id === id).meta.icon, '📚');
    assert.equal(nodes.filter(n => n.parent === id + '-folder').length, 701);
  }
  assert.ok(collections.settings['theme.reading']);
});

// The vault's SQLite file in a persisted test directory, while its Worker is stopped.
async function vaultDatabase(directory, call) {
  for (const file of await readdir(join(directory, 'do'), { withFileTypes: true, recursive: true })) {
    if (!file.isFile() || !file.name.endsWith('.sqlite')) continue;
    const db = new DatabaseSync(join(file.parentPath, file.name));
    try {
      if (db.prepare("SELECT 1 FROM sqlite_master WHERE name = 'file_sweep'").get()) return call(db);
    } finally {
      db.close();
    }
  }
  throw new Error('no vault database');
}

const schema = (ref, value) => assert.deepEqual(check(ref, value), [], ref);

// Stops the Worker and moves the vault's sweep clocks as if 30 days of six-hourly sweeps had passed with nothing put or
// named: the last sweep 6 hours back on the vault's clock and its observed clock 30 days on. `inspect` reads the stopped
// vault first. Starts the Worker again.
async function thirtyDaysLater(instance, directory, inspect = () => undefined) {
  await instance.close();
  const seen = await vaultDatabase(directory, (db) => {
    const result = inspect(db);
    db.prepare('UPDATE file_sweep SET at = at - ?, observed = observed + ?').run(FILE_SWEEP_EVERY_MS, UNUSED_FILE_GRACE_MS);
    return result;
  });
  return { instance: await start(directory, origin, quickCollection), seen };
}

test('the hosted sweep of unused files: member reports, refusals, compaction between sweeps, and R2 reclamation', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-sweep-'));
  let instance = await start(directory, origin, quickCollection);
  t.after(async () => {
    await instance.close();
    await rm(directory, { recursive: true, force: true });
  });
  const { provisioned, call } = await initialized(instance);
  const { desktop, phone1, recovery } = w.k;
  const named = fixture('named'), unused = fixture('unused'), forgotten = fixture('left out of the report'),
    putAgain = fixture('put again'), deleted = fixture('deleted');
  for (const file of [named, unused, forgotten, putAgain, deleted]) {
    assert.deepEqual(await call(desktop, 'PUT', file.path, file.bytes), { stored: true });
  }
  assert.deepEqual(await call(phone1, 'DELETE', deleted.path), { deleted: true });

  const status = await call(phone1, 'GET', '/v2/sweep');
  assert.deepEqual(status, { head: 3, compactedThrough: 0, lastSweepHead: 0, due: true, nextDueInMs: 0 });
  schema('transport.json#/$defs/sweepStatus', status);
  // The report lists the stored files no node names (and a hash the vault does not keep, which it ignores).
  const report = { since: 0, head: 3, unnamed: [unused.hash, putAgain.hash, fixture('never stored').hash] };
  schema('transport.json#/$defs/sweepReport', report);
  // Only an active ordinary member reports or reads: not the Recovery Kit, not a device outside the chain.
  assert.equal((await call(recovery, 'GET', '/v2/sweep', undefined, { status: 401 })).error, 'UNAUTHORIZED');
  assert.equal((await call(recovery, 'POST', '/v2/sweep', report, { status: 401 })).error, 'UNAUTHORIZED');
  const target = scoped('/v2/sweep');
  const stranger = makeRequest(key('sweep-stranger'), 'POST', target, report);
  assert.equal((await instance.fetch(target, stranger.init)).status, 401);
  for (const bad of [{ ...report, unnamed: ['NOT-A-HASH'] }, { ...report, extra: true }, { ...report, head: '3' },
    { head: 3, unnamed: [] }, { since: 0, head: 3 }, { ...report, unnamed: [unused.hash, unused.hash] }, { since: 0, head: 3, named: [] }])
    assert.equal((await call(desktop, 'POST', '/v2/sweep', bad, { status: 400 })).error, 'BAD_REQUEST', JSON.stringify(bad));
  assert.equal((await call(desktop, 'POST', '/v2/sweep', { ...report, head: 2 }, { status: 409 })).error, 'CHANGED');
  assert.equal((await call(desktop, 'POST', '/v2/sweep', { ...report, since: 1 }, { status: 409 })).error, 'CHANGED');
  // Nothing unapplied is acknowledged: a reporter that has not acknowledged `head` is not known to be level with it.
  assert.equal((await call(desktop, 'POST', '/v2/sweep', report, { status: 409 })).error, 'NOT_SYNCED');
  assert.deepEqual(await call(desktop, 'POST', '/v2/ack', { seq: 2 }), { acked: 2 });
  assert.equal((await call(desktop, 'POST', '/v2/sweep', report, { status: 409 })).error, 'NOT_SYNCED');
  assert.deepEqual(await call(desktop, 'POST', '/v2/ack', { seq: 3 }), { acked: 3 });
  // A lapsed vault takes no report and says none is due: no member could put a file back, so no file ages.
  await instance.update({ ...entitlement, revision: 2, state: 'lapsed' });
  assert.equal((await call(desktop, 'POST', '/v2/sweep', report, { status: 403 })).error, 'ENTITLEMENT_INACTIVE');
  assert.equal((await call(desktop, 'GET', '/v2/sweep', undefined, { status: 403 })).error, 'ENTITLEMENT_INACTIVE');
  await instance.update({ ...entitlement, revision: 3 });

  // `forgotten` is named by no node either, but the report leaves it out: it counts as named.
  const first = await call(desktop, 'POST', '/v2/sweep', report);
  assert.deepEqual(first, { stored: 4, named: 2, unnamed: 2, deleted: 0, head: 3, allNamed: false });
  schema('transport.json#/$defs/sweepResult', first);
  // Several members may report: the first that is due wins, the others wait 6 hours on the vault's clock.
  assert.equal((await call(phone1, 'POST', '/v2/sweep', { ...report, since: 3 }, { status: 409 })).error, 'NOT_DUE');
  const waiting = await call(phone1, 'GET', '/v2/sweep');
  assert.equal(waiting.lastSweepHead, 3);
  assert.equal(waiting.due, false);
  assert.ok(waiting.nextDueInMs > FILE_SWEEP_EVERY_MS - 60_000 && waiting.nextDueInMs <= FILE_SWEEP_EVERY_MS);
  // A move only reserved already stops the sweep (the vault still takes ordinary writes then).
  const reservation = { direction: 'to-personal', moveId: uuid4(), sourcePublicKey: provisioned.hubPublicKey,
    destinationPublicKey: key('sweep-personal-target').publicKey.toString('base64'), member: desktop.device };
  assert.equal((await instance.prepareTransfer(reservation)).ok, true);
  assert.equal((await call(desktop, 'POST', '/v2/sweep', { ...report, since: 3 }, { status: 409 })).error, 'MOVING');
  const reserved = await call(desktop, 'GET', '/v2/sweep');
  assert.deepEqual({ due: reserved.due, moving: reserved.moving }, { due: false, moving: true });
  schema('transport.json#/$defs/sweepStatus', reserved);
  assert.equal((await instance.stop(reservation)).outcome.result, 'refused');
  assert.equal((await call(desktop, 'POST', '/v2/sweep', { ...report, since: 3 }, { status: 409 })).error, 'NOT_DUE');
  assert.equal((await call(desktop, 'GET', '/v2/sweep')).moving, undefined);
  // A put of a file the vault already keeps restarts its 30 days.
  assert.deepEqual(await call(desktop, 'PUT', putAgain.path, putAgain.bytes), { stored: false });
  // Between the two sweeps the journal moves on and, as every acknowledgement and snapshot does, compacts past the last
  // sweep's head. That does not start any file's unnamed time over.
  assert.equal((await call(phone1, 'POST', '/v2/ops', seal(w, 'phone1', 1, 1, commands().p[0]))).seq, 4);
  const checkpoint = snapshotOf(w, 'desktop', 4, 1, 3, { [phone1.device]: 1 },
    [{ command: commands().p[0], device: phone1.device, seq: 4 }], 'worker-sweep-compacted');
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', checkpoint), { stored: true });
  for (const device of [desktop, phone1]) assert.deepEqual(await call(device, 'POST', '/v2/ack', { seq: 4 }), { acked: 4 });
  const bytesBefore = (await call(phone1, 'GET', '/v2/status')).bytes;

  let seen;
  ({ instance, seen } = await thirtyDaysLater(instance, directory, (db) => {
    assert.equal(db.prepare('SELECT COUNT(*) AS n FROM file_note WHERE hash = ?').get(deleted.hash).n, 0);
    assert.notEqual(db.prepare('SELECT put_at FROM file_note WHERE hash = ?').get(putAgain.hash).put_at, 0);
    return db.prepare('SELECT object FROM file_manifest WHERE hash = ?').get(unused.hash).object;
  }));
  let later = api(instance, provisioned.hubPublicKey);
  const bucket = await instance.mf.getR2Bucket('FILES', 'crescent-sync');
  assert.ok(await bucket.head(seen));
  assert.deepEqual(await later(phone1, 'GET', '/v2/sweep'), { head: 4, compactedThrough: 4, lastSweepHead: 3, due: true, nextDueInMs: 0 });
  // A phone reports too: any active ordinary member may, as any may DELETE /v2/blob.
  const second = { since: 3, head: 4, unnamed: [unused.hash, putAgain.hash] };
  assert.deepEqual(await later(phone1, 'POST', '/v2/sweep', second), { stored: 4, named: 2, unnamed: 1, deleted: 1, head: 4, allNamed: false });
  assert.equal((await later(phone1, 'GET', unused.path, undefined, { status: 404 })).error, 'NOT_FOUND');
  assert.deepEqual((await later(phone1, 'GET', '/v2/blobs')).blobs.map((blob) => blob.hash).sort(),
    [named.hash, forgotten.hash, putAgain.hash].sort());
  assert.equal((await later(phone1, 'GET', '/v2/status')).bytes, bytesBefore - unused.bytes.length);
  // The deleted file's object leaves R2 through the vault's reclamation queue; the kept files' objects and the
  // checkpoint's stay.
  await settle(async () => !await bucket.head(seen));
  const root = seen.slice(0, seen.indexOf('/') + 1);
  await settle(async () => (await bucket.list({ prefix: root })).objects.length === 4);
  const left = (await bucket.list({ prefix: root })).objects.map((object) => object.key.split('/').at(-1));
  for (const file of [named, forgotten, putAgain]) assert.ok(left.includes(file.hash));

  // 30 days on, `putAgain` has been unnamed for 30 days since its put, but the reporter cannot account for the entries
  // since the last sweep (touchedAll): every file counts as named at that one sweep.
  ({ instance } = await thirtyDaysLater(instance, directory));
  later = api(instance, provisioned.hubPublicKey);
  const doubt = { since: 4, head: 4, unnamed: [putAgain.hash], touchedAll: true };
  schema('transport.json#/$defs/sweepReport', doubt);
  assert.deepEqual(await later(desktop, 'POST', '/v2/sweep', doubt), { stored: 3, named: 3, unnamed: 0, deleted: 0, head: 4, allNamed: true });

  // Paused for a move home: MOVING again, and the status says no sweep is due while the move is under way.
  const outbound = { ...reservation, moveId: uuid4() };
  assert.equal((await instance.prepareTransfer(outbound)).ok, true);
  const intent = authorizeHostingTransfer({ source: Buffer.from(provisioned.hubPublicKey, 'base64'),
    destination: key('sweep-personal-target').publicKey, member: desktop.device, memberKey: desktop, moveId: outbound.moveId,
    membership: [w.create, w.addRecovery, w.addPhone1], checkpoint, files: inventory([named, forgotten, putAgain]) });
  assert.equal((await later(desktop, 'POST', '/v2/hosting/pause', { intent })).paused, true);
  assert.equal((await later(desktop, 'POST', '/v2/sweep', { since: 4, head: 4, unnamed: [] }, { status: 409 })).error, 'MOVING');
  const frozen = await later(phone1, 'GET', '/v2/sweep');
  assert.deepEqual({ head: frozen.head, due: frozen.due, moving: frozen.moving }, { head: 4, due: false, moving: true });
});

test('a put racing a sweep, a put that replaces a damaged file, a revoked device and a retired vault', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-sweep-race-'));
  let instance = await start(directory, origin, quickCollection);
  t.after(async () => {
    await instance.close();
    await rm(directory, { recursive: true, force: true });
  });
  const { provisioned, call } = await initialized(instance);
  const { desktop, phone1 } = w.k;
  const before = fixture('put as a sweep starts'), after = fixture('put as a sweep runs');
  const damaged = fixture('damaged in storage'), kept = fixture('kept');
  const files = [before, after, damaged, kept];
  for (const file of files) assert.deepEqual(await call(desktop, 'PUT', file.path, file.bytes), { stored: true });
  assert.deepEqual(await call(desktop, 'POST', '/v2/ack', { seq: 3 }), { acked: 3 });
  const report = { since: 0, head: 3, unnamed: [before.hash, after.hash, damaged.hash] };
  assert.deepEqual(await call(desktop, 'POST', '/v2/sweep', report), { stored: 4, named: 1, unnamed: 3, deleted: 0, head: 3, allNamed: false });
  // The object of `damaged` no longer holds its bytes. A put stores the file again under a new object, and the note of
  // the new manifest row starts over in the same transaction.
  let bucket = await instance.mf.getR2Bucket('FILES', 'crescent-sync');
  const damagedObject = (await bucket.list()).objects.map((object) => object.key).find((name) => name.endsWith('/' + damaged.hash));
  await bucket.put(damagedObject, Buffer.from('damaged'));
  assert.deepEqual(await call(phone1, 'PUT', damaged.path, damaged.bytes), { stored: true });

  ({ instance } = await thirtyDaysLater(instance, directory, (db) => {
    assert.notEqual(db.prepare('SELECT object FROM file_manifest WHERE hash = ?').get(damaged.hash).object, damagedObject);
    const note = db.prepare('SELECT put_at, age_from, unnamed_from FROM file_note WHERE hash = ?').get(damaged.hash);
    assert.ok(note.put_at > 0);
    assert.deepEqual({ age_from: note.age_from, unnamed_from: note.unnamed_from }, { age_from: 0, unnamed_from: null });
    for (const file of [before, after]) assert.equal(db.prepare('SELECT unnamed_from FROM file_note WHERE hash = ?').get(file.hash).unnamed_from, 0);
  }));
  const later = api(instance, provisioned.hubPublicKey);
  bucket = await instance.mf.getR2Bucket('FILES', 'crescent-sync');
  // `before` and `after` are due to go at this sweep, and members put them just before and just after it, in that order
  // (each call waits for the one before). Both orders leave a file stored: put first, its 30 days start over and the
  // sweep keeps it; sweep first, it goes and the put stores it again under a new object.
  const putBefore = await later(desktop, 'PUT', before.path, before.bytes);
  const swept = await later(desktop, 'POST', '/v2/sweep', { since: 3, head: 3, unnamed: [before.hash, after.hash, damaged.hash] });
  const putAfter = await later(phone1, 'PUT', after.path, after.bytes);
  assert.equal(putBefore.stored, false, 'the put before the sweep found the file there and restarted its 30 days');
  assert.equal(putAfter.stored, true, 'the put after the sweep stored the deleted file again');
  assert.deepEqual(swept, { stored: 4, named: 1, unnamed: 2, deleted: 1, head: 3, allNamed: false });
  // Reclamation finishes and leaves exactly the four files' current objects (the damaged copy and any deleted one go).
  await settle(async () => (await bucket.list()).objects.length === files.length && !await bucket.head(damagedObject));
  assert.deepEqual((await bucket.list()).objects.map((object) => object.key.split('/').at(-1)).sort(),
    files.map((file) => file.hash).sort());
  for (const file of files) assert.deepEqual(await later(phone1, 'GET', file.path), file.bytes);

  // A revoked device neither reads nor reports.
  assert.equal((await later(desktop, 'POST', '/v2/members', w.revokeAfterPhone1)).epoch, 2);
  assert.equal((await later(phone1, 'GET', '/v2/sweep', undefined, { status: 403 })).error, 'DEVICE_REVOKED');
  assert.equal((await later(phone1, 'POST', '/v2/sweep', { since: 3, head: 4, unnamed: [] }, { status: 403 })).error,
    'DEVICE_REVOKED');
  // A retired vault answers nothing.
  assert.deepEqual(await instance.retire(), { ok: true });
  const target = scoped('/v2/sweep');
  for (const method of ['GET', 'POST']) {
    const request = makeRequest(desktop, method, target, method === 'POST' ? { since: 3, head: 4, unnamed: [] } : undefined);
    assert.equal((await instance.fetch(target, request.init)).status, 404, method);
  }
});

test('a move answers MOVING from its booking to its end, and the upload into a new generation starts the sweep over', async (t) => {
  const box = await restartable(t, 'crescent-sync-worker-sweep-move-', quickReplay);
  let instance = box.instance;
  const { desktop, phone1 } = w.k;
  const kept = fixture('moved out and back'), unused = fixture('unnamed before the moves');
  const files = inventory([kept, unused]);
  const { provisioned, membership, home, homeReceipt, local, localTo } = await movedHome(instance, box.directory, {
    files: [kept, unused],
    // A sweep before the move leaves notes and a sweep head: `unused` is found unnamed. Booked and then paused, the move
    // home answers MOVING.
    beforeBooking: async ({ call: first }) => {
      assert.deepEqual(await first(desktop, 'POST', '/v2/ack', { seq: 3 }), { acked: 3 });
      assert.deepEqual(await first(desktop, 'POST', '/v2/sweep', { since: 0, head: 3, unnamed: [unused.hash] }),
        { stored: 2, named: 1, unnamed: 1, deleted: 0, head: 3, allNamed: false });
    },
    beforeSwitch: async ({ call: first }) => {
      assert.equal((await first(desktop, 'POST', '/v2/sweep', { since: 3, head: 3, unnamed: [] }, { status: 409 })).error, 'MOVING');
      const paused = await first(phone1, 'GET', '/v2/sweep');
      assert.deepEqual({ lastSweepHead: paused.lastSweepHead, due: paused.due, moving: paused.moving },
        { lastSweepHead: 3, due: false, moving: true });
      schema('transport.json#/$defs/sweepStatus', paused);
    },
  });
  // The switch retired the hosting: no sweep, and no status.
  const target = scoped('/v2/sweep');
  assert.equal((await instance.fetch(target, makeRequest(desktop, 'GET', target).init)).status, 404);
  assert.equal(home.direction, 'to-personal');

  // Back to Crescent Cloud, as a new generation. While the upload is staged the hosting has no chain yet: only the
  // uploading member is answered, on the move's own routes.
  const back = moveBack(homeReceipt);
  await retirementOver(instance, back);
  const second = await instance.prepareTransfer(back);
  const secondKey = Buffer.from(second.hubPublicKey, 'base64');
  const next = api(instance, second.hubPublicKey);
  const toCloud = localTo(secondKey);
  const snapshot = local((hub) => hub.bootstrap(desktop.device)).snapshot;
  const { offer } = toCloud('freeze', { intent: authorizeHostingTransfer({ source: desktop.publicKey, destination: secondKey,
    member: desktop.device, memberKey: desktop, moveId: back.moveId, previous: { index: 1, hash: hostingTransferHash(homeReceipt) },
    membership, checkpoint: snapshot, files }) });
  assert.deepEqual(await next(desktop, 'POST', '/v2/hosting/prepare', { offer, membership, checkpoint: snapshot }), { staged: true });
  assert.equal((await instance.fetch(target, makeRequest(phone1, 'GET', target).init)).status, 401);
  for (const file of [kept, unused]) {
    assert.deepEqual(await next(desktop, 'PUT', '/v2/hosting/' + back.moveId + '/blob/' + file.hash, file.bytes), { stored: true });
  }
  const { receipt } = await next(desktop, 'POST', '/v2/hosting/activate', { moveId: back.moveId });
  assert.equal(toCloud('complete', { receipt }).ok, true);
  // The new generation has swept nothing, and a sweep is due.
  assert.deepEqual(await next(phone1, 'GET', '/v2/sweep'), { head: 3, compactedThrough: 3, lastSweepHead: 0, due: true, nextDueInMs: 0 });
  await box.stop();
  await vaultDatabase(box.directory, (db) => {
    for (const table of ['file_note', 'file_sweep']) assert.equal(db.prepare(`SELECT COUNT(*) AS n FROM ${table}`).get().n, 0, table);
    assert.equal(db.prepare('SELECT COUNT(*) AS n FROM file_manifest').get().n, 2);
  });
  instance = await box.restart();
  const moved = api(instance, second.hubPublicKey);
  // No report's `since` is a head from before the move, and no acknowledgement came with it.
  assert.equal((await moved(desktop, 'POST', '/v2/sweep', { since: 3, head: 3, unnamed: [unused.hash] }, { status: 409 })).error, 'CHANGED');
  assert.equal((await moved(desktop, 'POST', '/v2/sweep', { since: 0, head: 3, unnamed: [unused.hash] }, { status: 409 })).error,
    'NOT_SYNCED');
  assert.deepEqual(await moved(desktop, 'POST', '/v2/ack', { seq: 3 }), { acked: 3 });
  // The first sweep counts no time: `unused` starts its 30 days now, as a file put now does.
  assert.deepEqual(await moved(desktop, 'POST', '/v2/sweep', { since: 0, head: 3, unnamed: [unused.hash] }),
    { stored: 2, named: 1, unnamed: 1, deleted: 0, head: 3, allNamed: false });
  await box.stop();
  await vaultDatabase(box.directory, (db) => {
    const { head, observed } = db.prepare('SELECT head, observed FROM file_sweep').get();
    assert.deepEqual({ head, observed }, { head: 3, observed: 0 });
    const { put_at: putAt, age_from: ageFrom, unnamed_from: unnamedFrom } =
      db.prepare('SELECT put_at, age_from, unnamed_from FROM file_note WHERE hash = ?').get(unused.hash);
    assert.deepEqual({ putAt, ageFrom, unnamedFrom }, { putAt: 0, ageFrom: 0, unnamedFrom: 0 });
  });
  assert.notEqual(second.hubPublicKey, provisioned.hubPublicKey);
});

// Hosting generations: Crescent Cloud hosting a vault again after its copy was retired (the vault moved to a computer
// when the plan ended, and the account pays again). Generation 1 moves home to the desktop's personal Hub with its sealed
// files, as at the end of a plan: booked for the member desktop, copied while Cloud serves, paused, made ready on the
// computer and switched, which retires generation 1. `beforeBooking` runs on the live hosting before the booking, and
// `beforeSwitch` while it is paused with the computer ready. Returns the home receipt and the personal Hub.
async function movedHome(instance, directory, { files: chosen, beforeBooking = async () => {}, beforeSwitch = async () => {} } = {}) {
  const { provisioned, call } = await initialized(instance);
  const { desktop, phone1 } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const files = chosen ?? [fixture('hosted twice')];
  const [file] = files;
  for (const each of files) assert.deepEqual(await call(desktop, 'PUT', each.path, each.bytes), { stored: true });
  await beforeBooking({ provisioned, call, file });
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'generation-home');
  const firstKey = Buffer.from(provisioned.hubPublicKey, 'base64');
  const { local, transfer: localTo } = personal(join(directory, 'personal.sqlite'));
  const home = { moveId: uuid4(), direction: 'to-personal', sourcePublicKey: provisioned.hubPublicKey,
    destinationPublicKey: desktop.publicKey.toString('base64'), generation: 1, member: desktop.device };
  assert.equal((await instance.prepareTransfer(home)).ok, true);
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', checkpoint), { stored: true });
  const toHome = localTo(firstKey);
  assert.deepEqual(toHome('receive', { moveId: home.moveId }), { ok: true });
  for (const each of files) {
    assert.equal(toHome('stage', { moveId: home.moveId, hash: each.hash, bytes: await call(phone1, 'GET', each.path) }).stored, true);
  }
  const intent = authorizeHostingTransfer({ source: firstKey, destination: desktop.publicKey, member: desktop.device,
    memberKey: desktop, moveId: home.moveId, membership, checkpoint, files: inventory(files) });
  assert.equal((await call(desktop, 'POST', '/v2/hosting/pause', { intent })).paused, true);
  const { ready } = toHome('ready', { intent, membership, checkpoint });
  await beforeSwitch({ provisioned, call, file });
  const { receipt: homeReceipt } = await moveCall(instance, desktop, '/v2/hosting/switch', { ready });
  assert.equal(toHome('open', { receipt: homeReceipt }).ok, true);
  return { provisioned, call, membership, file, files, checkpoint, home, homeReceipt, ready, local, localTo };
}

// The vault's tables and the rows each holds, while its Worker is stopped (SQLite's and the provider's own tables aside).
const vaultTables = (db) => Object.fromEntries(db.prepare("SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%' AND name NOT LIKE '_cf_%'")
  .all().map(({ name }) => [name, db.prepare(`SELECT COUNT(*) AS n FROM "${name}"`).get().n]));

test('a retired vault is hosted again as a new generation that continues the receipt chain it left with', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-generation-'));
  let instance = await start(directory, origin, quickReplay);
  t.after(async () => {
    await instance.close();
    await rm(directory, { recursive: true, force: true });
  });
  const { desktop, phone1, recovery } = w.k;
  const { provisioned, membership, file, checkpoint, home, homeReceipt, local, localTo } = await movedHome(instance, directory);
  // The computer is the Hub now, and the vault goes on there.
  assert.equal(local((hub) => hub.append(seal(w, 'phone1', 1, 1, commands().p[0]))).seq, 4);
  const nextCheckpoint = snapshotOf(w, 'desktop', 4, 1, 3, { [phone1.device]: 1 },
    [{ command: commands().p[0], device: phone1.device, seq: 4 }], 'generation-back');
  assert.equal(local((hub) => hub.putSnapshot(nextCheckpoint, Date.now())).stored, true);

  // The switch retired Crescent Cloud's copy; the accounts service's retirement of it is that one, retried. Generation 2
  // is not made before nothing of generation 1 is left.
  assert.deepEqual(await instance.retire({ generation: 1, reason: 'moved', moveId: home.moveId }), { ok: true });
  assert.equal((await instance.fetch(scoped('/v2/hello'))).status, 404);
  const back = { moveId: uuid4(), direction: 'to-cloud', sourcePublicKey: desktop.publicKey.toString('base64'),
    generation: 2, previousReceipt: homeReceipt };
  assert.equal((await instance.prepareTransfer(back)).error, 'RETIREMENT_PENDING');
  // No call for generation 1 reopens it, with or without the generation, and provisioning alone never makes generation 2.
  assert.equal((await instance.provision()).error, 'VAULT_RETIRED');
  assert.equal((await instance.provision({ generation: 1 })).error, 'VAULT_RETIRED');
  assert.equal((await instance.provision({ generation: 2 })).error, 'VAULT_RETIRED');
  assert.equal((await instance.prepareTransfer({ ...back, generation: 1 })).error, 'VAULT_RETIRED');
  assert.equal((await instance.prepareTransfer({ ...back, generation: undefined })).error, 'VAULT_RETIRED');
  const bucket = await instance.mf.getR2Bucket('FILES', 'crescent-sync');
  const root = (await instance.mf.getDurableObjectNamespace('VAULTS', 'crescent-sync')).idFromName(vault).toString() + '/';
  // Once it is all gone, the booking reaches the receipt check: no receipt, no new hosting.
  await settle(async () => (await instance.prepareTransfer({ ...back, previousReceipt: undefined })).error === 'UNAUTHORIZED');
  assert.deepEqual((await bucket.list({ prefix: root })).objects, []);

  // Only from the receipt the vault left with, and only from the computer that receipt names as the Hub.
  assert.equal((await instance.prepareTransfer({ ...back, sourcePublicKey: phone1.publicKey.toString('base64') })).error, 'UNAUTHORIZED');
  const tampered = { ...homeReceipt, payload: { ...homeReceipt.payload, head: homeReceipt.payload.head + 1 } };
  assert.equal((await instance.prepareTransfer({ ...back, previousReceipt: tampered })).error, 'UNAUTHORIZED');
  // Signed by both of its authorities, naming the same Hub, but not the receipt generation 1 left with.
  const elsewhere = key('another-transport');
  const files = inventory([file]);
  const stranger = acceptHostingTransfer(offerHostingTransfer(authorizeHostingTransfer({ source: elsewhere.publicKey,
    destination: desktop.publicKey, member: desktop.device, memberKey: desktop, moveId: uuid4(), membership, checkpoint, files }),
  elsewhere, membership, { destination: desktop.publicKey }), desktop, membership, { source: elsewhere.publicKey });
  assert.equal((await instance.prepareTransfer({ ...back, previousReceipt: stranger })).error, 'UNAUTHORIZED');
  assert.equal((await instance.prepareTransfer({ ...back, accountId: 'account-2' })).error, 'VAULT_BINDING_CONFLICT');
  // A move of generation 2 stopped before it was booked stays refused once generation 2 exists.
  const cancelledId = uuid4();
  assert.equal((await instance.stop({ moveId: cancelledId, direction: 'to-cloud', generation: 2 })).outcome.result, 'refused');
  assert.equal((await instance.prepareTransfer({ ...back, moveId: cancelledId })).error, 'MOVE_CANCELLED');

  // Generation 2: a fresh hosting with a new transport key.
  const second = await instance.prepareTransfer(back);
  assert.equal(second.ok, true);
  assert.notEqual(second.hubPublicKey, provisioned.hubPublicKey);
  assert.deepEqual(await instance.prepareTransfer(back), second);
  assert.equal((await instance.prepareTransfer({ ...back, generation: 3 })).error, 'GENERATION_CONFLICT');
  // Late or stale calls about generation 1 answer as for a retired vault, and its retirement retried changes nothing.
  assert.deepEqual(await instance.retire({ generation: 1, reason: 'moved', moveId: home.moveId }), { ok: true });
  assert.deepEqual(await instance.retire({ generation: 1 }), { ok: true });
  assert.equal((await instance.update({ ...entitlement, revision: 2 }, { generation: 1 })).error, 'NOT_FOUND');
  assert.equal((await instance.update({ ...entitlement, revision: 2 })).error, 'NOT_FOUND');
  // The move home's outcome stays, and committed first: a stop of it answers that.
  assert.equal((await instance.stop({ moveId: home.moveId, direction: 'to-personal' })).outcome.result, 'committed');
  // A stop naming generation 1 for generation 2's booking fences nothing.
  assert.equal((await instance.stop({ moveId: back.moveId, direction: 'to-cloud', generation: 1 })).error, 'NOT_FOUND');
  assert.equal((await instance.provision({ generation: 1 })).error, 'VAULT_RETIRED');
  assert.deepEqual(await instance.prepareTransfer(back), second);

  // The upload continues the receipt chain from the move home: an intent that starts the chain over is refused, and so
  // is a chain that does not hold the move home's membership tip.
  const secondKey = Buffer.from(second.hubPublicKey, 'base64');
  let next = api(instance, second.hubPublicKey);
  // The new hosting is empty, but its founder cannot start the vault over in it: it waits for the upload.
  assert.equal((await next(desktop, 'POST', '/v2/vault', w.create, { status: 409 })).error, 'MOVE_IN_PROGRESS');
  const fresh = authorizeHostingTransfer({ source: desktop.publicKey, destination: secondKey, member: desktop.device,
    memberKey: desktop, moveId: back.moveId, membership, checkpoint: nextCheckpoint, files });
  assert.equal((await next(desktop, 'POST', '/v2/hosting/preflight', { intent: fresh, membership, checkpoint: nextCheckpoint },
    { status: 400 })).error, 'BAD_HOSTING_TRANSFER');
  const previous = { index: homeReceipt.payload.index, hash: hostingTransferHash(homeReceipt) };
  const shortChain = [w.create, w.addRecovery];
  const shortCheckpoint = snapshotOf(w, 'desktop', 4, 1, 2, {}, [], 'generation-short-chain');
  const short = authorizeHostingTransfer({ source: desktop.publicKey, destination: secondKey, member: desktop.device,
    memberKey: desktop, moveId: back.moveId, previous, membership: shortChain, checkpoint: shortCheckpoint, files });
  assert.equal((await next(desktop, 'POST', '/v2/hosting/preflight', { intent: short, membership: shortChain,
    checkpoint: shortCheckpoint }, { status: 400 })).error, 'BAD_HOSTING_TRANSFER');
  const intent = authorizeHostingTransfer({ source: desktop.publicKey, destination: secondKey, member: desktop.device,
    memberKey: desktop, moveId: back.moveId, previous, membership, checkpoint: nextCheckpoint, files });
  assert.deepEqual(await next(desktop, 'POST', '/v2/hosting/preflight', { intent, membership, checkpoint: nextCheckpoint }),
    { ready: true });
  const toCloud = localTo(secondKey);
  const { offer } = toCloud('freeze', { intent });
  assert.deepEqual(await next(desktop, 'POST', '/v2/hosting/prepare', { offer, membership, checkpoint: nextCheckpoint }), { staged: true });
  // A restart keeps the booking, the anchor and the staged copy, and the pending generation takes entitlement updates.
  await instance.close();
  instance = await start(directory, origin, quickReplay);
  next = api(instance, second.hubPublicKey);
  assert.deepEqual(await instance.update({ ...entitlement, revision: 2, paidThrough: entitlement.paidThrough + 60_000 },
    { generation: 2 }), { ok: true, applied: true });
  assert.deepEqual(await next(desktop, 'PUT', '/v2/hosting/' + back.moveId + '/blob/' + file.hash, file.bytes), { stored: true });
  const { receipt } = await next(desktop, 'POST', '/v2/hosting/activate', { moveId: back.moveId });
  assert.equal(verifyHostingReceipt(receipt, membership, { source: desktop.publicKey, destination: secondKey, previous }).index,
    homeReceipt.payload.index + 1);
  assert.deepEqual((await instance.outcome({ moveId: back.moveId })).outcome.receipt, receipt);
  assert.equal(toCloud('complete', { receipt }).ok, true);

  // Generation 2 serves the vault as the computer had it, under its new key, and takes new writes.
  const hello = await (await instance.fetch(scoped('/v2/hello'))).json();
  assert.equal(hello.hub.publicKey, second.hubPublicKey);
  const bootstrap = await next(recovery, 'GET', '/v2/bootstrap');
  assert.deepEqual(bootstrap.membership, membership);
  assert.equal(bootstrap.head, 4);
  assert.deepEqual(await next(phone1, 'GET', file.path), file.bytes);
  assert.equal((await next(phone1, 'POST', '/v2/ops', seal(w, 'phone1', 1, 2, commands().p[1]))).seq, 5);
  assert.equal((await instance.update({ ...entitlement, revision: 3 }, { generation: 2 })).applied, true);
  // Generation 1's retirement, retried once more, still leaves generation 2 alone.
  assert.deepEqual(await instance.retire({ generation: 1 }), { ok: true });
  assert.equal((await next(phone1, 'GET', '/v2/ops?after=4&limit=10')).entries.length, 1);
  // A member's consent to take the vault home names the hosting it is about.
  const installation = uuid4(), moveId = uuid4();
  const destinationPublicKey = desktop.publicKey.toString('base64');
  const challenge = Buffer.concat([Buffer.from('crescent/v2/hosted-move\0'), Buffer.from(encode({
    account: accountId, destination: destinationPublicKey, device: phone1.device, installation, moveId, source: second.hubPublicKey, vault,
  }))]);
  const consent = { sourcePublicKey: second.hubPublicKey, destinationPublicKey, moveId, installation, device: phone1.device,
    proof: sign(phone1.privateKey, phone1.publicKey, challenge).toString('base64') };
  assert.deepEqual(await instance.verifyMoveMember({ ...consent, generation: 2 }), { ok: true });
  assert.equal((await instance.verifyMoveMember(consent)).error, 'UNAUTHORIZED');

  // Generation 2 moves home in turn, to the computer it came from, and its own move home is the anchor of generation 3.
  const again = { moveId: uuid4(), direction: 'to-personal', sourcePublicKey: second.hubPublicKey, destinationPublicKey,
    generation: 2, member: desktop.device };
  assert.equal((await instance.prepareTransfer({ ...again, generation: 1 })).error, 'VAULT_RETIRED');
  assert.equal((await instance.prepareTransfer(again)).ok, true);
  const homeAgain = snapshotOf(w, 'desktop', 5, 1, 3, { [phone1.device]: 2 }, [
    { command: commands().p[0], device: phone1.device, seq: 4 }, { command: commands().p[1], device: phone1.device, seq: 5 },
  ], 'generation-home-again');
  assert.deepEqual(await next(desktop, 'PUT', '/v2/snapshot', homeAgain), { stored: true });
  assert.deepEqual(toCloud('receive', { moveId: again.moveId }), { ok: true });
  assert.equal(toCloud('stage', { moveId: again.moveId, hash: file.hash, bytes: await next(phone1, 'GET', file.path) }).stored, true);
  const againIntent = authorizeHostingTransfer({ source: secondKey, destination: desktop.publicKey, member: desktop.device,
    memberKey: desktop, moveId: again.moveId, previous: { index: receipt.payload.index, hash: hostingTransferHash(receipt) },
    membership, checkpoint: homeAgain, files });
  assert.equal((await next(desktop, 'POST', '/v2/hosting/pause', { intent: againIntent })).paused, true);
  const { ready: readyAgain } = toCloud('ready', { intent: againIntent, membership, checkpoint: homeAgain });
  const { receipt: secondHome } = await moveCall(instance, desktop, '/v2/hosting/switch', { ready: readyAgain });
  assert.equal(toCloud('open', { receipt: secondHome }).ok, true);
  assert.deepEqual(await instance.retire({ generation: 2, reason: 'moved', moveId: again.moveId }), { ok: true });
  assert.equal((await instance.prepareTransfer({ ...back, moveId: uuid4() })).error, 'VAULT_RETIRED');
  const third = { ...back, moveId: uuid4(), generation: 3, previousReceipt: secondHome };
  await settle(async () => (await instance.prepareTransfer({ ...third, previousReceipt: undefined })).error === 'UNAUTHORIZED');
  // Generation 1's move home, or generation 2's arrival (whose destination is Crescent Cloud itself), are not it.
  assert.equal((await instance.prepareTransfer({ ...third, previousReceipt: homeReceipt })).error, 'UNAUTHORIZED');
  assert.equal((await instance.prepareTransfer({ ...third, previousReceipt: receipt })).error, 'UNAUTHORIZED');
  const thirdHosting = await instance.prepareTransfer(third);
  assert.equal(thirdHosting.ok, true);
  assert.notEqual(thirdHosting.hubPublicKey, second.hubPublicKey);
});

test('a vault retired before it ever left Crescent Cloud is not hosted again', async (t) => {
  const instance = await start(undefined, origin, quickReplay);
  t.after(instance.close);
  await initialized(instance);
  const { desktop } = w.k;
  assert.deepEqual(await instance.retire(), { ok: true });
  // A receipt that both of its authorities signed, naming the desktop as the Hub, from a transport that was never this
  // vault's: the retired hosting accepted no receipt at all, so nothing anchors a new hosting.
  const elsewhere = key('another-transport');
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'never-moved');
  const previousReceipt = acceptHostingTransfer(offerHostingTransfer(authorizeHostingTransfer({ source: elsewhere.publicKey,
    destination: desktop.publicKey, member: desktop.device, memberKey: desktop, moveId: uuid4(), membership, checkpoint, files: [] }),
  elsewhere, membership, { destination: desktop.publicKey }), desktop, membership, { source: elsewhere.publicKey });
  const back = { moveId: uuid4(), direction: 'to-cloud', sourcePublicKey: desktop.publicKey.toString('base64'), generation: 2 };
  await settle(async () => (await instance.prepareTransfer(back)).error === 'UNAUTHORIZED');
  assert.equal((await instance.prepareTransfer({ ...back, previousReceipt })).error, 'UNAUTHORIZED');
  assert.equal((await instance.provision({ generation: 2 })).error, 'VAULT_RETIRED');
  assert.equal((await instance.fetch(scoped('/v2/hello'))).status, 404);
});

test('a vault retired while Crescent Cloud was its Hub is not hosted again from its last receipt', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-generation-hub-'));
  const instance = await start(directory, origin, quickReplay);
  t.after(async () => {
    await instance.close();
    await rm(directory, { recursive: true, force: true });
  });
  const { desktop } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'generation-hub');
  // The vault started on the computer and moved to Crescent Cloud, which is deleted at day 90 while it is the Hub.
  const { local, transfer } = personal(join(directory, 'personal.sqlite'));
  local((hub) => {
    assert.equal(hub.createVault(w.create).ok, true);
    assert.equal(hub.appendMember(w.addRecovery).ok, true);
    assert.equal(hub.appendMember(w.addPhone1).ok, true);
    assert.equal(hub.putSnapshot(checkpoint).stored, true);
  });
  const up = { moveId: uuid4(), direction: 'to-cloud', sourcePublicKey: desktop.publicKey.toString('base64') };
  const provisioned = await instance.prepareTransfer(up);
  const hostedKey = Buffer.from(provisioned.hubPublicKey, 'base64');
  const toCloud = transfer(hostedKey);
  const { offer } = toCloud('freeze', { intent: authorizeHostingTransfer({ source: desktop.publicKey, destination: hostedKey,
    member: desktop.device, memberKey: desktop, moveId: up.moveId, membership, checkpoint, files: [] }) });
  const call = api(instance, provisioned.hubPublicKey);
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/prepare', { offer, membership, checkpoint }), { staged: true });
  const { receipt } = await call(desktop, 'POST', '/v2/hosting/activate', { moveId: up.moveId });
  assert.equal(toCloud('complete', { receipt }).ok, true);
  assert.deepEqual(await instance.retire(), { ok: true });
  // No computer holds the vault from that receipt on: it names Crescent Cloud's own key as the Hub.
  const again = { moveId: uuid4(), direction: 'to-cloud', sourcePublicKey: desktop.publicKey.toString('base64'), generation: 2 };
  await settle(async () => (await instance.prepareTransfer(again)).error === 'UNAUTHORIZED');
  assert.equal((await instance.prepareTransfer({ ...again, previousReceipt: receipt })).error, 'UNAUTHORIZED');
  assert.equal((await instance.prepareTransfer({ ...again, previousReceipt: receipt, sourcePublicKey: provisioned.hubPublicKey })).error,
    'UNAUTHORIZED');
});

test('a new hosting waits until nothing of the retired one is left, including the time its requests could be replayed', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-generation-wait-'));
  let instance = await start(directory);
  t.after(async () => {
    await instance.close();
    await rm(directory, { recursive: true, force: true });
  });
  const { provisioned, call } = await initialized(instance);
  const { desktop } = w.k;
  const file = fixture('purged before the next hosting');
  assert.deepEqual(await call(desktop, 'PUT', file.path, file.bytes), { stored: true });
  assert.deepEqual(await call(desktop, 'POST', '/v2/ack', { seq: 3 }), { acked: 3 });
  const lastRequest = Date.now();
  assert.deepEqual(await call(desktop, 'POST', '/v2/sweep', { since: 0, head: 3, unnamed: [file.hash] }),
    { stored: 1, named: 0, unnamed: 1, deleted: 0, head: 3, allNamed: false });
  const bucket = await instance.mf.getR2Bucket('FILES', 'crescent-sync');
  const root = (await instance.mf.getDurableObjectNamespace('VAULTS', 'crescent-sync')).idFromName(vault).toString() + '/';
  assert.equal((await bucket.list({ prefix: root })).objects.length, 1);
  const retiring = Date.now();
  assert.deepEqual(await instance.retire(), { ok: true });
  // The tables go first, then the R2 objects.
  await settle(async () => !(await bucket.list({ prefix: root })).objects.length);
  // The data is gone, but a request generation 1 signed minutes ago could still pass a fresh hosting's nonce check: same
  // members, same request targets. Generation 2 waits. A stop of one of its moves does not: the outcome outlives purges.
  const booking = { moveId: uuid4(), direction: 'to-cloud', sourcePublicKey: desktop.publicKey.toString('base64'),
    generation: 2, previousReceipt: {} };
  assert.equal((await instance.prepareTransfer(booking)).error, 'RETIREMENT_PENDING');
  const fenced = { moveId: uuid4(), direction: 'to-cloud', generation: 2 };
  assert.equal((await instance.stop(fenced)).outcome.result, 'refused');
  assert.equal((await instance.stop({ ...fenced, moveId: uuid4(), generation: 3 })).error, 'GENERATION_CONFLICT');
  await instance.close();
  await vaultDatabase(directory, (db) => {
    const rows = vaultTables(db);
    // Nothing of generation 1 is left but the tombstone, the empty counters every vault has, and the stopped move's fence.
    const kept = { hosted_retirement: 1, hub_meta: 1, hub_state: 1, hosted_usage: 1, hosted_outcome: 1 };
    for (const [table, count] of Object.entries(rows)) assert.equal(count, kept[table] ?? 0, table);
    assert.deepEqual(db.prepare('SELECT key FROM hub_meta').all().map((row) => row.key), ['schema_version']);
    assert.deepEqual({ ...db.prepare('SELECT head, compacted_through, epoch_start FROM hub_state').get() },
      { head: 0, compacted_through: 0, epoch_start: 0 });
    assert.deepEqual({ ...db.prepare('SELECT journal_bytes, file_bytes FROM hosted_usage').get() }, { journal_bytes: 0, file_bytes: 0 });
    const tombstone = db.prepare('SELECT generation, hub_key, receipt, replay_until, retired_at, cleared FROM hosted_retirement').get();
    assert.deepEqual({ generation: tombstone.generation, hubKey: tombstone.hub_key, receipt: tombstone.receipt, cleared: tombstone.cleared },
      { generation: 1, hubKey: provisioned.hubPublicKey, receipt: null, cleared: 0 });
    assert.ok(tombstone.replay_until >= lastRequest + 10 * 60_000, 'the newest nonce of generation 1 is kept for 10 minutes');
    // And whatever nonces it kept, a newer hosting waits the whole time a request signed before the retirement could still
    // pass, or still be reading its body: 25 minutes from the retirement.
    assert.ok(tombstone.retired_at >= retiring && tombstone.retired_at <= Date.now());
    assert.ok(tombstone.replay_until >= tombstone.retired_at + 25 * 60_000, 'the requests of the retired hosting are waited out');
  });
  instance = await start(directory);
  assert.equal((await instance.prepareTransfer(booking)).error, 'RETIREMENT_PENDING');
  assert.equal((await instance.prepareTransfer({ ...booking, moveId: fenced.moveId })).error, 'MOVE_CANCELLED');
});

// A Worker the test restarts, and closes once at the end.
async function restartable(t, prefix, script) {
  const directory = await mkdtemp(join(tmpdir(), prefix));
  const box = { directory, instance: await start(directory, origin, script) };
  t.after(async () => {
    await box.instance?.close();
    await rm(directory, { recursive: true, force: true });
  });
  box.stop = async () => {
    await box.instance.close();
    box.instance = null;
  };
  box.restart = async (again = script) => {
    if (box.instance) await box.instance.close();
    box.instance = await start(directory, origin, again);
    return box.instance;
  };
  return box;
}
const moveBack = (homeReceipt, more = {}) => ({ moveId: uuid4(), direction: 'to-cloud',
  sourcePublicKey: w.k.desktop.publicKey.toString('base64'), generation: 2, previousReceipt: homeReceipt, ...more });
// Waits until generation 1's purge and replay window are over: the booking then reaches the receipt check.
const retirementOver = (instance, booking) =>
  settle(async () => (await instance.prepareTransfer({ ...booking, previousReceipt: undefined })).error === 'UNAUTHORIZED');

test('a request signed for a retired hosting never acts on the generation that replaced it', async (t) => {
  const box = await restartable(t, 'crescent-sync-worker-generation-signed-', quickReplay);
  const instance = box.instance;
  const { desktop, phone1 } = w.k;
  let held;
  const { membership, file, home, homeReceipt, local, localTo } = await movedHome(instance, box.directory, {
    // phone1 signs the deletion of the vault's one file for generation 1, and the request is held back: it never reached
    // generation 1, so generation 1 never stored its nonce. The switch, which retires generation 1, comes late, once every
    // nonce generation 1 stored has expired.
    beforeSwitch: async ({ file: only }) => {
      held = makeRequest(phone1, 'DELETE', scoped(only.path));
      await new Promise((resolve) => setTimeout(resolve, 1_600));
    },
  });
  assert.deepEqual(await instance.retire({ generation: 1, reason: 'moved', moveId: home.moveId }), { ok: true });
  const back = moveBack(homeReceipt);
  await retirementOver(instance, back);
  // Generation 2, with the vault and its file uploaded again from the computer.
  const second = await instance.prepareTransfer(back);
  const secondKey = Buffer.from(second.hubPublicKey, 'base64');
  const next = api(instance, second.hubPublicKey);
  const checkpoint = local((hub) => hub.bootstrap(desktop.device)).snapshot;
  const previous = { index: homeReceipt.payload.index, hash: hostingTransferHash(homeReceipt) };
  const toCloud = localTo(secondKey);
  const { offer } = toCloud('freeze', { intent: authorizeHostingTransfer({ source: desktop.publicKey, destination: secondKey,
    member: desktop.device, memberKey: desktop, moveId: back.moveId, previous, membership, checkpoint, files: inventory([file]) }) });
  assert.deepEqual(await next(desktop, 'POST', '/v2/hosting/prepare', { offer, membership, checkpoint }), { staged: true });
  assert.deepEqual(await next(desktop, 'PUT', '/v2/hosting/' + back.moveId + '/blob/' + file.hash, file.bytes), { stored: true });
  const { receipt } = await next(desktop, 'POST', '/v2/hosting/activate', { moveId: back.moveId });
  assert.equal(toCloud('complete', { receipt }).ok, true);
  // The held deletion arrives while its timestamp is still fresh, from a member of generation 2 and to the same target,
  // and no nonce of it is stored anywhere. It was signed before generation 1 was retired: it was generation 1's.
  const late = await instance.fetch(scoped(file.path), held.init);
  assert.equal(late.status, 401, await late.text());
  assert.equal(late.headers.get('Crescent-Hub-Signature'), null);
  assert.deepEqual(await next(phone1, 'GET', file.path), file.bytes);
  assert.deepEqual((await next(phone1, 'GET', '/v2/blobs')).blobs, inventory([file]));
  // A request phone1 signs now is generation 2's.
  assert.deepEqual(await next(phone1, 'DELETE', file.path), { deleted: true });
});

test('a request still reading its body when its hosting is retired and replaced goes no further', async (t) => {
  const box = await restartable(t, 'crescent-sync-worker-generation-body-', quickReplay);
  let instance = box.instance;
  const { phone1 } = w.k;
  // phone1 starts a signed request to generation 1 whose body comes slowly. Meanwhile generation 1 switches, which
  // retires it, and generation 2 is made.
  const payload = Buffer.from(encode(w.addPhone2));
  const slow = makeRequest(phone1, 'POST', scoped('/v2/members'), payload);
  let release, answer;
  const released = new Promise((resolve) => { release = resolve; });
  const { homeReceipt } = await movedHome(instance, box.directory, {
    beforeSwitch: async () => {
      let parts = 0;
      const body = new ReadableStream({
        async pull(controller) {
          if (parts++ === 0) return controller.enqueue(new Uint8Array(payload.subarray(0, 1)));
          await released;
          controller.enqueue(new Uint8Array(payload.subarray(1)));
          controller.close();
        },
      });
      answer = instance.fetch(scoped('/v2/members'), { ...slow.init, body, duplex: 'half' });
      await new Promise((resolve) => setTimeout(resolve, 300));
    },
  });
  const back = moveBack(homeReceipt);
  await retirementOver(instance, back);
  const second = await instance.prepareTransfer(back);
  assert.equal(second.ok, true);
  release();
  const response = await answer;
  assert.equal(response.status, 404, await response.text());
  assert.equal(response.headers.get('Crescent-Hub-Signature'), null);
  // Generation 2 holds nothing of it, not even its nonce.
  await box.stop();
  await vaultDatabase(box.directory, (db) => assert.equal(
    db.prepare('SELECT COUNT(*) AS n FROM request_nonce WHERE nonce = ?').get(slow.init.headers['Crescent-Nonce']).n, 0));
  instance = await box.restart();
  assert.equal((await (await instance.fetch(scoped('/v2/hello'))).json()).hub.publicKey, second.hubPublicKey);
});

test('a retirement, a stop or a booking of a generation other than the live or the next one changes nothing', async (t) => {
  const box = await restartable(t, 'crescent-sync-worker-generation-next-', quickReplay);
  const instance = box.instance;
  const { phone1 } = w.k;
  const { provisioned, home, homeReceipt } = await movedHome(instance, box.directory, {
    // Generation 1 is live, paused for its move home. Generation 2 or later has not started, so its retirement, or a
    // stop naming it, is not generation 1's.
    beforeSwitch: async ({ call, file, provisioned: live }) => {
      assert.equal((await instance.retire({ generation: 2 })).error, 'GENERATION_CONFLICT');
      assert.equal((await instance.retire({ generation: 3 })).error, 'GENERATION_CONFLICT');
      assert.equal((await instance.retire({ generation: 2, reason: 'moved', moveId: uuid4() })).error, 'GENERATION_CONFLICT');
      assert.equal((await instance.stop({ moveId: uuid4(), direction: 'to-cloud', generation: 2 })).error, 'GENERATION_CONFLICT');
      assert.equal((await instance.fetch(scoped('/v2/hello'))).status, 200);
      assert.deepEqual(await call(phone1, 'GET', file.path), file.bytes);
      assert.equal((await instance.provision()).hubPublicKey, live.hubPublicKey);
    },
  });
  assert.deepEqual(await instance.retire({ generation: 1, reason: 'moved', moveId: home.moveId }), { ok: true });
  const back = moveBack(homeReceipt);
  await retirementOver(instance, back);
  // Only generation 2 can follow: booking, provisioning, stopping or retiring generation 3 would skip it.
  assert.equal((await instance.prepareTransfer({ ...back, generation: 3 })).error, 'GENERATION_CONFLICT');
  assert.equal((await instance.provision({ generation: 3 })).error, 'GENERATION_CONFLICT');
  assert.equal((await instance.stop({ moveId: back.moveId, direction: 'to-cloud', generation: 3 })).error, 'GENERATION_CONFLICT');
  assert.equal((await instance.retire({ generation: 3 })).error, 'GENERATION_CONFLICT');
  // A booking of generation 2 that was never made can be retired. Generation 3 is the next one then.
  assert.deepEqual(await instance.retire({ generation: 2 }), { ok: true });
  assert.equal((await instance.prepareTransfer(back)).error, 'VAULT_RETIRED');
  const third = { ...back, moveId: uuid4(), generation: 3 };
  assert.equal((await instance.prepareTransfer({ ...third, generation: 4 })).error, 'GENERATION_CONFLICT');
  await retirementOver(instance, third);
  const hosted = await instance.prepareTransfer(third);
  assert.equal(hosted.ok, true);
  assert.notEqual(hosted.hubPublicKey, provisioned.hubPublicKey);
  // Generation 3 is live: a retirement or a stop of generation 4 leaves it alone.
  assert.equal((await instance.retire({ generation: 4 })).error, 'GENERATION_CONFLICT');
  assert.equal((await instance.stop({ moveId: third.moveId, direction: 'to-cloud', generation: 4 })).error, 'GENERATION_CONFLICT');
  assert.deepEqual(await instance.prepareTransfer(third), hosted);
});

// 121 commands after the 3 membership records: 124 journal entries and 2 key wraps, so that the first batch of a
// retired vault's purge (128 rows) stops inside the membership records.
async function fillJournal(call) {
  const envelopes = Array.from({ length: 121 }, (_, i) => seal(w, 'desktop', 1, i + 1,
    cmd('purge-' + i, [pin('purge-pin-' + i, 'home', 'https://example.invalid/' + i, 'Pin ' + i)]), i + 3));
  for (let i = 0; i < envelopes.length; i += 50) {
    const group = envelopes.slice(i, i + 50);
    assert.equal((await call(w.k.desktop, 'POST', '/v2/ops/batch', { envelopes: group })).receipts.length, group.length);
  }
}
const vaultRoot = async (instance) => {
  const bucket = await instance.mf.getR2Bucket('FILES', 'crescent-sync');
  const root = (await instance.mf.getDurableObjectNamespace('VAULTS', 'crescent-sync')).idFromName(vault).toString() + '/';
  return async () => (await bucket.list({ prefix: root })).objects.length;
};

test('a retired vault whose purge stops inside its membership records opens again and finishes the purge', async (t) => {
  const box = await restartable(t, 'crescent-sync-worker-purge-order-', slowPurge);
  let instance = box.instance;
  const { call } = await initialized(instance);
  await fillJournal(call);
  const file = fixture('purged across a restart');
  assert.deepEqual(await call(w.k.desktop, 'PUT', file.path, file.bytes), { stored: true });
  assert.deepEqual(await instance.retire(), { ok: true });
  // The purge's first batch runs a second later, and this Worker would run the next one an hour after it.
  await new Promise((resolve) => setTimeout(resolve, 3_000));
  await box.stop();
  await vaultDatabase(box.directory, (db) => {
    assert.equal(db.prepare('SELECT COUNT(*) AS n FROM journal').get().n, 0, 'the first batch ran');
    assert.equal(db.prepare('SELECT COUNT(*) AS n FROM wraps').get().n, 0);
    // The newest records went first: what is left is the start of the chain.
    assert.deepEqual(db.prepare('SELECT idx FROM records ORDER BY idx').all().map((row) => row.idx), [1]);
  });
  // Started again, the vault opens: the accounts service's retry of the retirement reaches it, and the purge goes on.
  instance = await box.restart(bundle);
  assert.deepEqual(await instance.retire(), { ok: true });
  const objects = await vaultRoot(instance);
  await settle(async () => await objects() === 0);
  await box.stop();
  await vaultDatabase(box.directory, (db) => {
    assert.equal(db.prepare('SELECT COUNT(*) AS n FROM records').get().n, 0);
    assert.equal(db.prepare('SELECT COUNT(*) AS n FROM hosted_account').get().n, 0);
  });
});

test('a switch whose answer was lost: the retry is answered the same receipt, after the retirement and the purge too, until both sides have the outcome', async (t) => {
  const box = await restartable(t, 'crescent-sync-worker-lost-switch-', quickReplay);
  let instance = box.instance;
  const { desktop, phone1 } = w.k;
  const { home, homeReceipt, ready } = await movedHome(instance, box.directory);
  // The computer opened on the receipt, but suppose the answer had not reached it: it asks again, and again later.
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/switch', { ready }), { receipt: homeReceipt });
  // The accounts service's retirement of the copy is the one the switch made: it purges the hosting.
  assert.deepEqual(await instance.retire({ generation: 1, reason: 'moved', moveId: home.moveId }), { ok: true });
  const back = moveBack(homeReceipt);
  await retirementOver(instance, back);
  instance = await box.restart();
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/switch', { ready }), { receipt: homeReceipt });
  // The move's outcome, by its id alone: to the computer its booking named, and to the accounts service of its account.
  const fromComputer = await moveCall(instance, desktop, '/v2/hosting/outcome', { moveId: home.moveId });
  assert.deepEqual({ result: fromComputer.outcome.result, receipt: fromComputer.outcome.receipt }, { result: 'committed', receipt: homeReceipt });
  const target = scoped('/v2/hosting/outcome');
  const other = await instance.fetch(target, makeRequest(phone1, 'POST', target, { moveId: home.moveId }).init);
  assert.equal(other.status, 401);
  assert.equal((await instance.outcome({ moveId: home.moveId, accountId: 'account-2' })).error, 'NOT_FOUND');
  assert.equal((await instance.outcome({ moveId: uuid4() })).error, 'NOT_FOUND');
  // A later booking, generation 2, leaves it.
  assert.equal((await instance.prepareTransfer(back)).ok, true);
  assert.deepEqual((await instance.outcome({ moveId: home.moveId })).outcome.receipt, homeReceipt);
  // The accounts service records it first, then the computer acknowledges it: the evidence goes then, and only then.
  assert.deepEqual(await instance.ack({ moveId: home.moveId }), { ok: true });
  assert.deepEqual(await instance.ack({ moveId: home.moveId }), { ok: true });
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/switch', { ready }), { receipt: homeReceipt });
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/acknowledge', { moveId: home.moveId }), {});
  const { outcome } = await instance.outcome({ moveId: home.moveId });
  assert.deepEqual({ result: outcome.result, receipt: outcome.receipt, recorded: outcome.recorded,
    acknowledged: outcome.acknowledged, released: outcome.released },
  { result: 'committed', receipt: null, recorded: true, acknowledged: true, released: true });
  assert.equal((await moveCall(instance, desktop, '/v2/hosting/switch', { ready }, { status: 409 })).error, 'MOVE_IN_PROGRESS');
  // The move id stays fenced: a stop of it answers committed, never refused.
  assert.equal((await instance.stop({ moveId: home.moveId, direction: 'to-personal' })).outcome.result, 'committed');
  await box.stop();
  await vaultDatabase(box.directory, (db) => assert.deepEqual(
    { ...db.prepare('SELECT result, evidence, released FROM hosted_outcome WHERE move_id = ?').get(home.moveId) },
    { result: 'committed', evidence: null, released: 1 }));
});

test('the day-90 purge closes a paused move home inside Sync first: the switch is refused and the computer drops its copy', async (t) => {
  const box = await restartable(t, 'crescent-sync-worker-purge-paused-', quickReplay);
  let instance = box.instance;
  const { provisioned, call } = await initialized(instance);
  const { desktop } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const cloudKey = Buffer.from(provisioned.hubPublicKey, 'base64');
  const file = fixture('purged while paused');
  assert.deepEqual(await call(desktop, 'PUT', file.path, file.bytes), { stored: true });
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'purge-paused');
  const home = { moveId: uuid4(), direction: 'to-personal', sourcePublicKey: provisioned.hubPublicKey,
    destinationPublicKey: desktop.publicKey.toString('base64'), member: desktop.device };
  assert.equal((await instance.prepareTransfer(home)).ok, true);
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', checkpoint), { stored: true });
  const { local, transfer } = personal(join(box.directory, 'personal.sqlite'));
  const fromCloud = transfer(cloudKey);
  assert.deepEqual(fromCloud('receive', { moveId: home.moveId }), { ok: true });
  assert.equal(fromCloud('stage', { moveId: home.moveId, hash: file.hash, bytes: file.bytes }).stored, true);
  const intent = authorizeHostingTransfer({ source: cloudKey, destination: desktop.publicKey, member: desktop.device,
    memberKey: desktop, moveId: home.moveId, membership, checkpoint, files: inventory([file]) });
  assert.equal((await call(desktop, 'POST', '/v2/hosting/pause', { intent })).paused, true);
  const { ready } = fromCloud('ready', { intent, membership, checkpoint });
  // The purge is not a move: no retirement as moved takes it, before or after.
  assert.equal((await instance.retire({ generation: 1, reason: 'moved', moveId: home.moveId })).error, 'VAULT_NOT_MOVED');
  assert.deepEqual(await instance.retire(), { ok: true });
  assert.equal((await instance.retire({ generation: 1, reason: 'moved', moveId: home.moveId })).error, 'VAULT_NOT_MOVED');
  // It closed the move first, with Crescent Cloud's signed refusal of the booking.
  const { outcome } = await instance.outcome({ moveId: home.moveId });
  assert.deepEqual({ result: outcome.result, reason: outcome.reason }, { result: 'refused', reason: 'purge' });
  verifyHostingRefusal(outcome.refusal, { vault, moveId: home.moveId, direction: 'to-personal', authority: cloudKey });
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/switch', { ready }, { status: 409 }),
    { error: 'MOVE_CANCELLED', refusal: outcome.refusal });
  // A retired generation never serves again, also once its purge is done and the Worker started again.
  assert.equal((await instance.fetch(scoped('/v2/hello'))).status, 404);
  const objects = await vaultRoot(instance);
  await settle(async () => await objects() === 0);
  instance = await box.restart();
  assert.equal((await instance.fetch(scoped('/v2/hello'))).status, 404);
  assert.equal((await instance.provision()).error, 'VAULT_RETIRED');
  assert.equal((await instance.prepareTransfer(home)).error, 'MOVE_CANCELLED');
  // The computer, back online, asks for the outcome and deletes its installed copy on that refusal alone.
  const asked = await moveCall(instance, desktop, '/v2/hosting/outcome', { moveId: home.moveId });
  assert.deepEqual(asked.outcome.refusal, outcome.refusal);
  assert.deepEqual(fromCloud('discard', { moveId: home.moveId, refusal: asked.outcome.refusal }), { ok: true });
  assert.deepEqual(fromCloud('discard', { moveId: home.moveId, refusal: asked.outcome.refusal }), { ok: true });
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/acknowledge', { moveId: home.moveId }), {});
  assert.deepEqual(await instance.ack({ moveId: home.moveId }), { ok: true });
  assert.equal((await instance.outcome({ moveId: home.moveId })).outcome.released, true);
});

test('a retirement as moved needs the switch of that move, from this generation: an unmoved, paused or inherited state is refused', async (t) => {
  const box = await restartable(t, 'crescent-sync-worker-retire-moved-', quickReplay);
  let instance = box.instance;
  const { desktop, phone1 } = w.k;
  const { home, homeReceipt, membership, file, local, localTo } = await movedHome(instance, box.directory, {
    beforeBooking: async () => {
      assert.equal((await instance.retire({ generation: 1, reason: 'moved', moveId: uuid4() })).error, 'VAULT_NOT_MOVED');
      assert.equal((await instance.fetch(scoped('/v2/hello'))).status, 200);
    },
    beforeSwitch: async ({ call }) => {
      // Paused, the computer ready: not moved until the switch.
      const { moveId } = (await call(desktop, 'GET', '/v2/hosting/status'));
      assert.equal((await instance.retire({ generation: 1, reason: 'moved', moveId })).error, 'VAULT_NOT_MOVED');
      assert.equal((await call(desktop, 'GET', '/v2/hosting/status')).state.phase, 'paused');
      assert.equal(await instance.refused('/retire', { generation: 1, reason: 'moved' }), 500);
      assert.equal(await instance.refused('/retire', { generation: 1, reason: 'purge', moveId }), 500);
      assert.equal(await instance.refused('/retire', { generation: 1 }), 500);
    },
  });
  assert.equal((await instance.retire({ generation: 1, reason: 'moved', moveId: uuid4() })).error, 'VAULT_NOT_MOVED');
  assert.deepEqual(await instance.retire({ generation: 1, reason: 'moved', moveId: home.moveId }), { ok: true });
  // Generation 2: an upload back. Its state carries the upload's receipt, which names the computer as the source.
  assert.equal(local((hub) => hub.append(seal(w, 'phone1', 1, 1, commands().p[0]))).seq, 4);
  const checkpoint = snapshotOf(w, 'desktop', 4, 1, 3, { [phone1.device]: 1 },
    [{ command: commands().p[0], device: phone1.device, seq: 4 }], 'retire-moved-back');
  assert.equal(local((hub) => hub.putSnapshot(checkpoint, Date.now())).stored, true);
  const back = moveBack(homeReceipt);
  await retirementOver(instance, back);
  const second = await instance.prepareTransfer(back);
  const secondKey = Buffer.from(second.hubPublicKey, 'base64');
  const next = api(instance, second.hubPublicKey);
  const toCloud = localTo(secondKey);
  const { offer } = toCloud('freeze', { intent: authorizeHostingTransfer({ source: desktop.publicKey, destination: secondKey,
    member: desktop.device, memberKey: desktop, moveId: back.moveId,
    previous: { index: homeReceipt.payload.index, hash: hostingTransferHash(homeReceipt) }, membership, checkpoint,
    files: inventory([file]) }) });
  assert.deepEqual(await next(desktop, 'POST', '/v2/hosting/prepare', { offer, membership, checkpoint }), { staged: true });
  assert.deepEqual(await next(desktop, 'PUT', '/v2/hosting/' + back.moveId + '/blob/' + file.hash, file.bytes), { stored: true });
  const { receipt } = await next(desktop, 'POST', '/v2/hosting/activate', { moveId: back.moveId });
  assert.equal(toCloud('complete', { receipt }).ok, true);
  // Generation 1's retirement as moved, retried, still answers ok and leaves generation 2 alone.
  assert.deepEqual(await instance.retire({ generation: 1, reason: 'moved', moveId: home.moveId }), { ok: true });
  // Generation 2 never moved: neither the move home it inherited nor its own arrival retires it.
  assert.equal((await instance.retire({ generation: 2, reason: 'moved', moveId: home.moveId })).error, 'VAULT_NOT_MOVED');
  assert.equal((await instance.retire({ generation: 2, reason: 'moved', moveId: back.moveId })).error, 'VAULT_NOT_MOVED');
  // Not even with its state marked moved: the receipt it holds is not one this generation's key signed as the source.
  await box.stop();
  await vaultDatabase(box.directory, (db) => db.prepare(
    "UPDATE hub_meta SET value = json_set(value, '$.phase', 'moved') WHERE key = 'hosting_authority'").run());
  instance = await box.restart();
  assert.equal((await instance.retire({ generation: 2, reason: 'moved', moveId: back.moveId })).error, 'VAULT_NOT_MOVED');
  assert.equal((await instance.fetch(scoped('/v2/hello'))).status, 200);
});

test('a source frozen for an upload into a new generation that is purged resumes on the refusal the purge signed', async (t) => {
  const box = await restartable(t, 'crescent-sync-worker-purge-upload-', quickReplay);
  let instance = box.instance;
  const { desktop, phone1 } = w.k;
  const { home, homeReceipt, membership, file, local, localTo } = await movedHome(instance, box.directory);
  assert.deepEqual(await instance.retire({ generation: 1, reason: 'moved', moveId: home.moveId }), { ok: true });
  assert.equal(local((hub) => hub.append(seal(w, 'phone1', 1, 1, commands().p[0]))).seq, 4);
  const checkpoint = snapshotOf(w, 'desktop', 4, 1, 3, { [phone1.device]: 1 },
    [{ command: commands().p[0], device: phone1.device, seq: 4 }], 'purge-upload');
  assert.equal(local((hub) => hub.putSnapshot(checkpoint, Date.now())).stored, true);
  const back = moveBack(homeReceipt);
  await retirementOver(instance, back);
  const second = await instance.prepareTransfer(back);
  const secondKey = Buffer.from(second.hubPublicKey, 'base64');
  const next = api(instance, second.hubPublicKey);
  const toCloud = localTo(secondKey);
  const { offer } = toCloud('freeze', { intent: authorizeHostingTransfer({ source: desktop.publicKey, destination: secondKey,
    member: desktop.device, memberKey: desktop, moveId: back.moveId,
    previous: { index: homeReceipt.payload.index, hash: hostingTransferHash(homeReceipt) }, membership, checkpoint,
    files: inventory([file]) }) });
  assert.deepEqual(await next(desktop, 'POST', '/v2/hosting/prepare', { offer, membership, checkpoint }), { staged: true });
  assert.deepEqual(await next(desktop, 'PUT', '/v2/hosting/' + back.moveId + '/blob/' + file.hash, file.bytes), { stored: true });
  const pending = seal(w, 'phone1', 1, 2, commands().p[1]);
  assert.equal(local((hub) => hub.append(pending)).error, 'MOVE_IN_PROGRESS');
  // The plan lapses with the upload staged, and the day-90 deletion purges generation 2. The source is offline.
  assert.deepEqual(await instance.update({ ...entitlement, revision: 2, state: 'lapsed' }, { generation: 2 }),
    { ok: true, applied: true });
  assert.deepEqual(await instance.retire({ generation: 2 }), { ok: true });
  // The purge closed the upload, with generation 2's signed refusal of the booking, and nothing activates it any more.
  const stopped = await instance.stop({ moveId: back.moveId, direction: 'to-cloud', generation: 2 });
  assert.deepEqual({ result: stopped.outcome.result, reason: stopped.outcome.reason }, { result: 'refused', reason: 'purge' });
  verifyHostingRefusal(stopped.outcome.refusal, { vault, moveId: back.moveId, direction: 'to-cloud', authority: secondKey });
  const objects = await vaultRoot(instance);
  await settle(async () => await objects() === 0);
  await box.stop();
  await vaultDatabase(box.directory, (db) => {
    const rows = vaultTables(db);
    for (const table of ['records', 'journal', 'snapshot', 'file_manifest', 'hosted_account', 'hosted_transfer',
      'hosted_transfer_file', 'request_nonce', 'collect_object']) assert.equal(rows[table], 0, table);
    assert.deepEqual(db.prepare('SELECT move_id, result FROM hosted_outcome ORDER BY result').all().map((row) => ({ ...row })),
      [{ move_id: home.moveId, result: 'committed' }, { move_id: back.moveId, result: 'refused' }]);
  });
  instance = await box.restart();
  // The source comes back: the outcome route gives it the refusal, signed by the key it pinned, and it resumes on it.
  const asked = await moveCall(instance, desktop, '/v2/hosting/outcome', { moveId: back.moveId });
  assert.deepEqual(asked.outcome.refusal, stopped.outcome.refusal);
  assert.equal(toCloud('abort', { refusal: asked.outcome.refusal }).ok, true);
  assert.equal(local((hub) => hub.append(pending)).seq, 5);
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/acknowledge', { moveId: back.moveId }), {});
  assert.equal((await instance.outcome({ moveId: back.moveId })).outcome.released, false);
  assert.deepEqual(await instance.ack({ moveId: back.moveId }), { ok: true });
  assert.equal((await instance.outcome({ moveId: back.moveId })).outcome.released, true);
  // Its id stays refused when the next upload books generation 3.
  assert.equal((await instance.prepareTransfer({ ...back, generation: 3 })).error, 'MOVE_CANCELLED');
});

test('a pause whose deadline comes after an earlier alarm still closes on time: the alarm that fired arms the next task', async (t) => {
  const box = await restartable(t, 'crescent-sync-worker-pause-behind-', quickPauseBehindCollection);
  const instance = box.instance;
  const { provisioned, call } = await initialized(instance);
  const { desktop } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const cloudKey = Buffer.from(provisioned.hubPublicKey, 'base64');
  const gone = fixture('deleted before the pause');
  assert.deepEqual(await call(desktop, 'PUT', gone.path, gone.bytes), { stored: true });
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'pause-behind-collection');
  const home = { moveId: uuid4(), direction: 'to-personal', sourcePublicKey: provisioned.hubPublicKey,
    destinationPublicKey: desktop.publicKey.toString('base64'), member: desktop.device };
  assert.equal((await instance.prepareTransfer(home)).ok, true);
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', checkpoint), { stored: true });
  // The deletion queues its R2 object: the alarm is due in a second. The pause's deadline, 3 s away, waits behind it.
  assert.deepEqual(await call(desktop, 'DELETE', gone.path), { deleted: true });
  const intent = authorizeHostingTransfer({ source: cloudKey, destination: desktop.publicKey, member: desktop.device,
    memberKey: desktop, moveId: home.moveId, membership, checkpoint, files: [] });
  assert.equal((await call(desktop, 'POST', '/v2/hosting/pause', { intent })).paused, true);
  await new Promise((resolve) => setTimeout(resolve, 6_000));
  // Nothing but the alarm ran: the reclamation, then the pause's deadline it armed when it fired.
  await box.stop();
  await vaultDatabase(box.directory, (db) => {
    assert.deepEqual({ ...db.prepare('SELECT result, reason FROM hosted_outcome WHERE move_id = ?').get(home.moveId) },
      { result: 'refused', reason: 'stalled' });
    assert.equal(db.prepare('SELECT COUNT(*) AS n FROM collect_object').get().n, 0);
  });
});

// The same Worker, closing a paused move home 1.5 s after its pause, with the alarm that closes it an hour away instead
// of a second after the deadline: a pause whose deadline passed before any alarm ran. Only this test bundle changes.
const lateAlarmPause = build({
  entryPoints: [fileURLToPath(new URL('index.mjs', import.meta.url))],
  bundle: true,
  format: 'esm',
  platform: 'neutral',
  external: ['cloudflare:*', 'node:*'],
  write: false,
  plugins: [{
    name: 'late-alarm-pause',
    setup(builder) {
      builder.onLoad({ filter: /[\\/]worker[\\/]hosting\.mjs$/ }, async ({ path }) => {
        const source = await readFile(path, 'utf8');
        let contents = source;
        for (const [from, to] of [['export const PAUSE_MS = 15 * 60 * 1000;', 'export const PAUSE_MS = 1_500;'],
          ['await this.objects.arm(Date.now() + PAUSE_MS + 1_000);', 'await this.objects.arm(Date.now() + PAUSE_MS + 3_600_000);']]) {
          if (!contents.includes(from)) throw new Error('hosting.mjs no longer says ' + from);
          contents = contents.replace(from, to);
        }
        return { contents, loader: 'js', resolveDir: dirname(path) };
      });
    },
  }],
});

test('a repeated pause past its deadline is answered MOVE_CANCELLED, its refusal committed first, before any alarm ran', async (t) => {
  const box = await restartable(t, 'crescent-sync-worker-pause-late-', lateAlarmPause);
  const instance = box.instance;
  const { provisioned, call } = await initialized(instance);
  const { desktop } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const cloudKey = Buffer.from(provisioned.hubPublicKey, 'base64');
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'pause-past-deadline');
  const home = { moveId: uuid4(), direction: 'to-personal', sourcePublicKey: provisioned.hubPublicKey,
    destinationPublicKey: desktop.publicKey.toString('base64'), member: desktop.device };
  assert.equal((await instance.prepareTransfer(home)).ok, true);
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', checkpoint), { stored: true });
  const intent = authorizeHostingTransfer({ source: cloudKey, destination: desktop.publicKey, member: desktop.device,
    memberKey: desktop, moveId: home.moveId, membership, checkpoint, files: [] });
  const paused = await call(desktop, 'POST', '/v2/hosting/pause', { intent });
  assert.equal(paused.paused, true);
  // The reply is lost, and the deadline passes before any alarm runs. The same pause again is never answered paused:
  // the computer must not install a copy that has no chance to switch.
  await new Promise((resolve) => setTimeout(resolve, Math.max(0, paused.deadline - Date.now()) + 300));
  assert.equal((await call(desktop, 'POST', '/v2/hosting/pause', { intent }, { status: 409 })).error, 'MOVE_CANCELLED');
  await box.stop();
  // The refusal was committed by that call, not rolled back with its failed answer.
  await vaultDatabase(box.directory, (db) => assert.deepEqual(
    { ...db.prepare('SELECT result, reason FROM hosted_outcome WHERE move_id = ?').get(home.moveId) },
    { result: 'refused', reason: 'stalled' }));
});

test('a finished move is answered its outcome before any hosting or generation check, also after its generation retired', async (t) => {
  const box = await restartable(t, 'crescent-sync-worker-finished-', quickReplay);
  let instance = box.instance;
  const { home, homeReceipt } = await movedHome(instance, box.directory);
  // Generation 1 left with its move home, which retired it. Accounts retries the booking.
  const finished = await instance.prepareTransfer(home);
  assert.equal(finished.error, 'MOVE_FINISHED');
  assert.deepEqual({ result: finished.outcome.result, generation: finished.outcome.generation, receipt: finished.outcome.receipt },
    { result: 'committed', generation: 1, receipt: homeReceipt });
  // A terminal result comes before any generation check: a stop naming a later generation answers it too.
  assert.equal((await instance.stop({ moveId: home.moveId, direction: 'to-personal', generation: 5 })).outcome.result,
    'committed');
  // And after the purge, and a restart.
  await retirementOver(instance, moveBack(homeReceipt));
  instance = await box.restart();
  assert.equal((await instance.prepareTransfer(home)).error, 'MOVE_FINISHED');
  assert.equal((await instance.prepareTransfer({ ...home, generation: 2 })).error, 'MOVE_FINISHED');
});

test('a stale retirement, also the first call after a restart, never lowers the tombstone or confirms another move', async (t) => {
  const box = await restartable(t, 'crescent-sync-worker-stale-retire-', quickReplay);
  let instance = box.instance;
  const { provisioned, home, homeReceipt } = await movedHome(instance, box.directory);
  // Generation 1 left with its move home. The accounts service retires the booked generation 2 before it starts.
  assert.deepEqual(await instance.retire({ generation: 2 }), { ok: true });
  // With no live hosting, an older moved retirement is confirmed only for the move it left with.
  assert.equal((await instance.retire({ generation: 1, reason: 'moved', moveId: uuid4() })).error, 'VAULT_NOT_MOVED');
  assert.equal((await instance.retire({ generation: 2, reason: 'moved', moveId: home.moveId })).error, 'VAULT_NOT_MOVED');
  assert.deepEqual(await instance.retire({ generation: 1, reason: 'moved', moveId: home.moveId }), { ok: true });
  // Each stale call is the first one after a restart.
  instance = await box.restart();
  assert.deepEqual(await instance.retire({ generation: 1 }), { ok: true });
  instance = await box.restart();
  assert.deepEqual(await instance.retire({ generation: 1, reason: 'moved', moveId: home.moveId }), { ok: true });
  instance = await box.restart();
  assert.equal((await instance.retire({ generation: 1, reason: 'moved', moveId: uuid4() })).error, 'VAULT_NOT_MOVED');
  instance = await box.restart();
  assert.equal((await instance.retire({ accountId: 'account-2', generation: 1 })).error, 'NOT_FOUND');
  await box.stop();
  await vaultDatabase(box.directory, (db) => assert.equal(db.prepare('SELECT generation FROM hosted_retirement').get().generation, 2));
  // Generation 2 never starts: the next hosting is generation 3, with a new key.
  instance = await box.restart();
  const back = moveBack(homeReceipt);
  assert.equal((await instance.prepareTransfer(back)).error, 'VAULT_RETIRED');
  const third = { ...back, moveId: uuid4(), generation: 3 };
  await retirementOver(instance, third);
  const hosted = await instance.prepareTransfer(third);
  assert.equal(hosted.ok, true);
  assert.notEqual(hosted.hubPublicKey, provisioned.hubPublicKey);
  instance = await box.restart();
  assert.deepEqual(await instance.retire({ generation: 1 }), { ok: true });
  assert.deepEqual(await instance.retire({ generation: 2 }), { ok: true });
  assert.equal((await instance.prepareTransfer(back)).error, 'VAULT_RETIRED');
  assert.deepEqual(await instance.prepareTransfer(third), hosted);
});

test('the accounts service contract: argument errors, the open shape, stop by generation, coverage, and a rebooked upload', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-contract-'));
  const instance = await start(directory);
  t.after(async () => { await instance.close(); await rm(directory, { recursive: true, force: true }); });
  const { desktop } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'worker-contract');
  const file = fixture('contract upload');
  const { local, transfer } = personal(join(directory, 'personal.sqlite'));
  local((hub) => {
    assert.equal(hub.createVault(w.create).ok, true);
    assert.equal(hub.appendMember(w.addRecovery).ok, true);
    assert.equal(hub.appendMember(w.addPhone1).ok, true);
    assert.equal(hub.putSnapshot(checkpoint).stored, true);
    assert.equal(hub.putBlob(desktop.device, file.hash, file.bytes.toString('base64')).stored, true);
  });
  const sourcePublicKey = desktop.publicKey.toString('base64');
  // Every malformed argument is a TypeError, a pin's malformed encoding and an upper-case move id too.
  const malformed = { moveId: uuid4(), direction: 'to-cloud', sourcePublicKey, founder: w.create.device, entitlement };
  assert.equal(await instance.refused('/prepare-transfer', { ...malformed, sourcePublicKey: '%%%' }), 500);
  assert.equal(await instance.refused('/prepare-transfer', { ...malformed, moveId: malformed.moveId.toUpperCase() }), 500);
  assert.equal(await instance.refused('/stop', { moveId: uuid4(), direction: 'to-cloud', reason: 'kept', generation: 0 }), 500);
  // The two verification calls never throw: malformed input is UNAUTHORIZED.
  assert.deepEqual(await instance.verifyMoveMember({ moveId: uuid4(), installation: uuid4(), sourcePublicKey: '%%%',
    destinationPublicKey: sourcePublicKey, device: desktop.device, proof: 'x', generation: 'two' }), { ok: false, error: 'UNAUTHORIZED' });
  assert.deepEqual(await instance.verifyPlacementClaim({ installation: 'x', sourcePublicKey: '%%%', moves: 'none' }),
    { ok: false, error: 'UNAUTHORIZED' });

  // An upload's destination is optional: Cloud's own key.
  const first = { moveId: uuid4(), direction: 'to-cloud', sourcePublicKey };
  const pin = await instance.prepareTransfer(first);
  assert.equal(pin.ok, true);
  // Its exact retry, with other coverage at the same revision, is a billing conflict.
  assert.equal((await instance.prepareTransfer({ ...first, entitlement: { ...entitlement, paidThrough: entitlement.paidThrough + 1 } }))
    .error, 'BILLING_REVISION_CONFLICT');
  const open = { moveId: first.moveId, direction: 'to-cloud', generation: 1, result: 'open', state: 'registered',
    recorded: false, acknowledged: false, released: false };
  assert.deepEqual(await instance.outcome({ moveId: first.moveId }), { ok: true, outcome: open });
  // A stop naming a generation that has not started closes nothing.
  assert.equal((await instance.stop({ moveId: first.moveId, direction: 'to-cloud', generation: 2 })).error, 'GENERATION_CONFLICT');
  assert.deepEqual(await instance.outcome({ moveId: first.moveId }), { ok: true, outcome: open });

  // The computer checks and freezes. The upload is stopped before its offer arrives, and the accounts service books the
  // next one: the one registration is the next booking's now.
  const hostedKey = Buffer.from(pin.hubPublicKey, 'base64');
  const toCloud = transfer(hostedKey);
  const call = api(instance, pin.hubPublicKey);
  const intent = authorizeHostingTransfer({ source: desktop.publicKey, destination: hostedKey, member: desktop.device,
    memberKey: desktop, moveId: first.moveId, membership, checkpoint, files: inventory([file]) });
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/preflight', { intent, membership, checkpoint }), { ready: true });
  const { offer } = toCloud('freeze', { intent });
  const stopped = await instance.stop({ moveId: first.moveId, direction: 'to-cloud' });
  assert.equal(stopped.outcome.result, 'refused');
  assert.deepEqual(await instance.prepareTransfer({ moveId: uuid4(), direction: 'to-cloud', sourcePublicKey }), pin);
  // The stopped upload's own steps now fail authentication (401), not MOVE_CANCELLED. The computer resolves any such
  // answer with the move-scoped outcome, signed with its original pin, and resumes on that refusal alone.
  for (const [path, payload] of [['/v2/hosting/preflight', { intent, membership, checkpoint }],
    ['/v2/hosting/prepare', { offer, membership, checkpoint }]]) {
    const late = makeRequest(desktop, 'POST', scoped(path), payload);
    assert.equal((await instance.fetch(scoped(path), late.init)).status, 401, path);
  }
  const { outcome } = await moveCall(instance, desktop, '/v2/hosting/outcome', { moveId: first.moveId });
  assert.deepEqual(outcome, stopped.outcome);
  assert.deepEqual(toCloud('abort', { refusal: outcome.refusal }), { ok: true });
  assert.equal(local((hub) => hub.append(seal(w, 'phone1', 1, 1, commands().p[0]))).seq, 4);
});

// The re-review of step 1 (review-notes/astra-rereview-step1-pr370.md, C1 to C5): the contract says what these do.
test('the accounts service contract, re-review: verification calls never throw, a refused booking delivers no coverage, and the booking order', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-rereview-'));
  const instance = await start(directory);
  t.after(async () => { await instance.close(); await rm(directory, { recursive: true, force: true }); });
  const { desktop, recovery } = w.k;
  // C3: no argument, null, an array, a string or a number: UNAUTHORIZED, never a TypeError.
  for (const method of ['verifyPlacementClaim', 'verifyMoveMember']) {
    for (const args of [[], [null], [[]], ['claim'], [7]]) {
      assert.deepEqual(await instance.verifyRaw(method, args), { ok: false, error: 'UNAUTHORIZED' }, method + JSON.stringify(args));
    }
  }

  const provisioned = await instance.provision();
  const hubPublicKey = provisioned.hubPublicKey;
  const sourcePublicKey = desktop.publicKey.toString('base64');
  const home = { direction: 'to-personal', sourcePublicKey: hubPublicKey, destinationPublicKey: sourcePublicKey };
  // C2: a move home of an empty hosting is NOT_READY before its member is looked at.
  assert.equal((await instance.prepareTransfer({ ...home, moveId: uuid4(), member: recovery.device })).error, 'NOT_READY');
  const call = api(instance, hubPublicKey);
  assert.equal((await call(desktop, 'POST', '/v2/vault', w.create)).seq, 1);
  assert.equal((await call(desktop, 'POST', '/v2/members', w.addRecovery)).seq, 2);
  assert.equal((await call(desktop, 'POST', '/v2/members', w.addPhone1)).seq, 3);

  // C2: a lapsed upload into a hosting that holds data: the coverage is checked before the data.
  const lapsed = { ...entitlement, revision: 2, state: 'lapsed' };
  const upload = (coverage) => instance.prepareTransfer({ moveId: uuid4(), direction: 'to-cloud', sourcePublicKey, entitlement: coverage });
  assert.equal((await upload(lapsed)).error, 'ENTITLEMENT_INACTIVE');
  // C1: that refused booking delivered nothing: the same revision is still new to updateEntitlement.
  assert.deepEqual(await instance.update(lapsed), { ok: true, applied: true });
  // A delayed booking with the older paid revision does not replace the stored coverage, which decides.
  assert.equal((await upload(entitlement)).error, 'ENTITLEMENT_INACTIVE');
  const renewed = { ...entitlement, revision: 3 };
  assert.deepEqual(await instance.update(renewed), { ok: true, applied: true });
  assert.equal((await upload(renewed)).error, 'MOVE_IN_PROGRESS');

  // C2: an open move home. Pins come first; then the same move id with another member is VAULT_BINDING_CONFLICT and
  // another move id is MOVE_IN_PROGRESS, both before the member's eligibility (a Recovery Kit is no ordinary member).
  const booked = { ...home, moveId: uuid4(), member: desktop.device };
  assert.deepEqual(await instance.prepareTransfer(booked), { ok: true, vault, hubPublicKey });
  assert.deepEqual(await instance.prepareTransfer(booked), { ok: true, vault, hubPublicKey });
  assert.equal((await instance.prepareTransfer({ ...booked, destinationPublicKey: hubPublicKey })).error, 'UNAUTHORIZED');
  assert.equal((await instance.prepareTransfer({ ...booked, member: recovery.device })).error, 'VAULT_BINDING_CONFLICT');
  assert.equal((await instance.prepareTransfer({ ...home, moveId: uuid4(), member: recovery.device })).error, 'MOVE_IN_PROGRESS');
  // Once it ended, the member is what is refused.
  assert.equal((await instance.stop({ moveId: booked.moveId, direction: 'to-personal' })).outcome.result, 'refused');
  assert.equal((await instance.prepareTransfer({ ...home, moveId: uuid4(), member: recovery.device })).error, 'UNAUTHORIZED');
  assert.equal((await instance.prepareTransfer({ ...home, moveId: uuid4(), member: desktop.device })).ok, true);
});

test('an upload\'s signed steps after a stop, a rebooking by the same member and a release, and the live receipt after release (re-review C4, C5)', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-replies-'));
  const instance = await start(directory);
  t.after(async () => { await instance.close(); await rm(directory, { recursive: true, force: true }); });
  const { desktop } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'worker-replies');
  const file = fixture('rebooked upload');
  const { local, transfer } = personal(join(directory, 'personal.sqlite'));
  local((hub) => {
    assert.equal(hub.createVault(w.create).ok, true);
    assert.equal(hub.appendMember(w.addRecovery).ok, true);
    assert.equal(hub.appendMember(w.addPhone1).ok, true);
    assert.equal(hub.putSnapshot(checkpoint).stored, true);
    assert.equal(hub.putBlob(desktop.device, file.hash, file.bytes.toString('base64')).stored, true);
  });
  const sourcePublicKey = desktop.publicKey.toString('base64');
  const first = { moveId: uuid4(), direction: 'to-cloud', sourcePublicKey };
  const pin = await instance.prepareTransfer(first);
  const hostedKey = Buffer.from(pin.hubPublicKey, 'base64');
  const toCloud = transfer(hostedKey);
  const call = api(instance, pin.hubPublicKey);
  const intentFor = (moveId) => authorizeHostingTransfer({ source: desktop.publicKey, destination: hostedKey,
    member: desktop.device, memberKey: desktop, moveId, membership, checkpoint, files: inventory([file]) });
  const blobOf = (moveId) => '/v2/hosting/' + moveId + '/blob/' + file.hash;
  const { offer: stale } = toCloud('freeze', { intent: intentFor(first.moveId) });
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/prepare', { offer: stale, membership, checkpoint }), { staged: true });
  const stopped = await instance.stop({ moveId: first.moveId, direction: 'to-cloud' });
  assert.deepEqual(toCloud('abort', { refusal: stopped.outcome.refusal }), { ok: true });

  // The next booking, by the same member, is staged: that member authenticates again, so the stopped move's late steps
  // are 409 MOVE_CANCELLED (before it staged they were 401, as the accounts service contract test shows).
  const second = { moveId: uuid4(), direction: 'to-cloud', sourcePublicKey };
  assert.deepEqual(await instance.prepareTransfer(second), pin);
  const intent = intentFor(second.moveId);
  const { offer } = toCloud('freeze', { intent });
  const prepared = { offer, membership, checkpoint };
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/prepare', prepared), { staged: true });
  assert.equal((await call(desktop, 'POST', '/v2/hosting/prepare', { offer: stale, membership, checkpoint }, { status: 409 })).error,
    'MOVE_CANCELLED');
  assert.equal((await call(desktop, 'PUT', blobOf(first.moveId), file.bytes, { status: 409 })).error, 'MOVE_CANCELLED');
  assert.equal((await call(desktop, 'POST', '/v2/hosting/activate', { moveId: first.moveId }, { status: 409 })).error, 'MOVE_CANCELLED');

  // Activated. While the evidence is kept, prepare and activate replay the receipt and preflight is ready; a blob PUT of
  // the committed move is 409 MOVE_IN_PROGRESS.
  assert.deepEqual(await call(desktop, 'PUT', blobOf(second.moveId), file.bytes), { stored: true });
  const { receipt } = await call(desktop, 'POST', '/v2/hosting/activate', { moveId: second.moveId });
  assert.deepEqual((await call(desktop, 'POST', '/v2/hosting/activate', { moveId: second.moveId })).receipt, receipt);
  assert.deepEqual((await call(desktop, 'POST', '/v2/hosting/prepare', prepared)).receipt, receipt);
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/preflight', { intent, membership, checkpoint }), { ready: true });
  assert.equal((await call(desktop, 'PUT', blobOf(second.moveId), file.bytes, { status: 409 })).error, 'MOVE_IN_PROGRESS');
  assert.equal(toCloud('complete', { receipt }).ok, true);

  // Both sides acknowledged: the outcome's receipt is released, and no step replays it any more. They answer 409
  // MOVE_IN_PROGRESS, which the computer resolves with the move-scoped outcome.
  assert.deepEqual(await instance.ack({ moveId: second.moveId }), { ok: true });
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/acknowledge', { moveId: second.moveId }), {});
  const released = (await instance.outcome({ moveId: second.moveId })).outcome;
  assert.deepEqual({ released: released.released, receipt: released.receipt }, { released: true, receipt: null });
  for (const [path, payload] of [['/v2/hosting/prepare', prepared], ['/v2/hosting/activate', { moveId: second.moveId }],
    ['/v2/hosting/preflight', { intent, membership, checkpoint }]]) {
    assert.equal((await call(desktop, 'POST', path, payload, { status: 409 })).error, 'MOVE_IN_PROGRESS', path);
  }
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/outcome', { moveId: second.moveId }), { outcome: released });
  // C5: the release is of the move's outcome only. The live hosting serves under that receipt, and its status shows it
  // to members.
  assert.deepEqual((await call(desktop, 'GET', '/v2/hosting/status')).state.receipt, receipt);
  // The stopped move keeps its answer after all this.
  assert.equal((await call(desktop, 'POST', '/v2/hosting/activate', { moveId: first.moveId }, { status: 409 })).error, 'MOVE_CANCELLED');
});

// The second re-review of step 1 (review-notes/astra-rereview2-step1-pr370.md, R4, R5 and R7).
test('a pause past its deadline is recorded stalled whichever call closes it first: a stop, the outcome or the purge (re-review 2 R5)', async (t) => {
  const box = await restartable(t, 'crescent-sync-worker-stall-order-', lateAlarmPause);
  const instance = box.instance;
  const { provisioned, call } = await initialized(instance);
  const { desktop } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const cloudKey = Buffer.from(provisioned.hubPublicKey, 'base64');
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'stall-order');
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', checkpoint), { stored: true });
  // A booked move home pauses, and its deadline passes with no alarm run (this bundle's alarm is an hour late).
  const overdue = async () => {
    const home = { moveId: uuid4(), direction: 'to-personal', sourcePublicKey: provisioned.hubPublicKey,
      destinationPublicKey: desktop.publicKey.toString('base64'), member: desktop.device };
    assert.equal((await instance.prepareTransfer(home)).ok, true);
    const intent = authorizeHostingTransfer({ source: cloudKey, destination: desktop.publicKey, member: desktop.device,
      memberKey: desktop, moveId: home.moveId, membership, checkpoint, files: [] });
    const paused = await call(desktop, 'POST', '/v2/hosting/pause', { intent });
    assert.equal(paused.paused, true);
    await new Promise((resolve) => setTimeout(resolve, Math.max(0, paused.deadline - Date.now()) + 300));
    // A status read closes nothing: it still shows the pause.
    assert.equal((await call(desktop, 'GET', '/v2/hosting/status')).state.phase, 'paused');
    return home;
  };
  const stalled = (outcome) => assert.deepEqual({ result: outcome.result, reason: outcome.reason, signed: Boolean(outcome.refusal) },
    { result: 'refused', reason: 'stalled', signed: true });
  // The stop first: it closes the pause, and records stalled, not its own reason. The outcome then answers the same.
  const first = await overdue();
  const stopped = await instance.stop({ moveId: first.moveId, direction: 'to-personal', reason: 'keep' });
  stalled(stopped.outcome);
  assert.deepEqual(await instance.outcome({ moveId: first.moveId }), stopped);
  assert.equal((await call(desktop, 'GET', '/v2/hosting/status')).state.phase, 'active');
  // The outcome first: the same reason, and the stop then answers that outcome.
  const second = await overdue();
  const read = await instance.outcome({ moveId: second.moveId });
  stalled(read.outcome);
  assert.deepEqual(await instance.stop({ moveId: second.moveId, direction: 'to-personal', reason: 'keep' }), read);
  // The day-90 purge first: the same.
  const third = await overdue();
  assert.deepEqual(await instance.retire({ generation: 1 }), { ok: true });
  stalled((await instance.outcome({ moveId: third.moveId })).outcome);
});

test('an upload stopped before its source froze, and an uploader removed after activation: each answer and its outcome (re-review 2 R4, R7)', async (t) => {
  const directory = await mkdtemp(join(tmpdir(), 'crescent-sync-worker-replies-2-'));
  const instance = await start(directory);
  t.after(async () => { await instance.close(); await rm(directory, { recursive: true, force: true }); });
  const { desktop, phone1, recovery } = w.k;
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'worker-replies-2');
  const file = fixture('stopped before the freeze');
  const { local, transfer } = personal(join(directory, 'personal.sqlite'));
  local((hub) => {
    assert.equal(hub.createVault(w.create).ok, true);
    assert.equal(hub.appendMember(w.addRecovery).ok, true);
    assert.equal(hub.appendMember(w.addPhone1).ok, true);
    assert.equal(hub.putSnapshot(checkpoint).stored, true);
    assert.equal(hub.putBlob(desktop.device, file.hash, file.bytes.toString('base64')).stored, true);
  });
  const sourcePublicKey = desktop.publicKey.toString('base64');
  const first = { moveId: uuid4(), direction: 'to-cloud', sourcePublicKey };
  const pin = await instance.prepareTransfer(first);
  const hostedKey = Buffer.from(pin.hubPublicKey, 'base64');
  const toCloud = transfer(hostedKey);
  const call = api(instance, pin.hubPublicKey);
  const intentFor = (moveId) => authorizeHostingTransfer({ source: desktop.publicKey, destination: hostedKey,
    member: desktop.device, memberKey: desktop, moveId, membership, checkpoint, files: inventory([file]) });

  // R7: the accounts service stops the booked upload before the computer froze. The preflight answers MOVE_CANCELLED,
  // and the move-scoped outcome is the signed refusal.
  const intent = intentFor(first.moveId);
  const stopped = await instance.stop({ moveId: first.moveId, direction: 'to-cloud' });
  assert.equal(stopped.outcome.result, 'refused');
  assert.equal((await call(desktop, 'POST', '/v2/hosting/preflight', { intent, membership, checkpoint }, { status: 409 })).error,
    'MOVE_CANCELLED');
  const { outcome } = await moveCall(instance, desktop, '/v2/hosting/outcome', { moveId: first.moveId });
  assert.deepEqual(outcome, stopped.outcome);
  // The source never froze: it serves. It ends the attempt on that refusal for good, so a delayed freeze of the move is
  // refused, and only then acknowledges.
  assert.equal(toCloud('status', {}).state, null);
  assert.deepEqual(toCloud('abort', { refusal: outcome.refusal }), { ok: true });
  assert.equal(toCloud('freeze', { intent }).error, 'MOVE_CANCELLED');
  assert.equal(toCloud('status', {}).state, null);
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/acknowledge', { moveId: first.moveId }), {});

  // R4: the next booking by the same member activates. Before the computer has the answer, the other ordinary device
  // removes it: its exact activation retry is 403 DEVICE_REVOKED, and the move-scoped outcome still says committed.
  const second = { moveId: uuid4(), direction: 'to-cloud', sourcePublicKey };
  assert.deepEqual(await instance.prepareTransfer(second), pin);
  const next = intentFor(second.moveId);
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/preflight', { intent: next, membership, checkpoint }), { ready: true });
  const { offer } = toCloud('freeze', { intent: next });
  assert.deepEqual(await call(desktop, 'POST', '/v2/hosting/prepare', { offer, membership, checkpoint }), { staged: true });
  assert.deepEqual(await call(desktop, 'PUT', '/v2/hosting/' + second.moveId + '/blob/' + file.hash, file.bytes), { stored: true });
  const { receipt } = await call(desktop, 'POST', '/v2/hosting/activate', { moveId: second.moveId });
  const removal = revokeRecord({ vault, prev: w.addPhone1, index: 4, newEpoch: 2, signerKey: phone1, device: desktop.device,
    remaining: [phone1, recovery], newVaultKey: w.K[2] });
  assert.equal((await call(phone1, 'POST', '/v2/members', removal)).epoch, 2);
  assert.equal((await call(desktop, 'POST', '/v2/hosting/activate', { moveId: second.moveId }, { status: 403 })).error,
    'DEVICE_REVOKED');
  const committed = (await moveCall(instance, desktop, '/v2/hosting/outcome', { moveId: second.moveId })).outcome;
  assert.deepEqual({ result: committed.result, receipt: committed.receipt }, { result: 'committed', receipt });
  assert.equal(toCloud('complete', { receipt: committed.receipt }).ok, true);
  assert.deepEqual(await moveCall(instance, desktop, '/v2/hosting/acknowledge', { moveId: second.moveId }), {});
});

// The review of #335 to #344 at c03aca4f (review-notes/astra-review-stack-335-344.md).

test('the exact committed checkpoint, sent again after its object went missing or bad, repairs its reference and replaces nothing (P2)', async (t) => {
  const instance = await start();
  t.after(instance.close);
  const { call } = await initialized(instance);
  const { desktop, phone1 } = w.k;
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'worker-repair');
  const hash = sha256(Buffer.from(encode(checkpoint))).toString('hex');
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', checkpoint), { stored: true });
  const bucket = await instance.mf.getR2Bucket('FILES', 'crescent-sync');
  const objects = async () => (await bucket.list()).objects.map((object) => object.key).filter((name) => name.endsWith('/' + hash));
  for (const damage of [(object) => bucket.delete(object), (object) => bucket.put(object, Buffer.from('damaged'))]) {
    const [object] = await objects();
    await damage(object);
    assert.equal((await call(phone1, 'GET', '/v2/bootstrap', undefined, { status: 503 })).error, 'UNAVAILABLE');
    // The same signed bytes again: acknowledged as already stored, and the reference now names a good object.
    assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', checkpoint), { stored: false });
    assert.deepEqual((await call(phone1, 'GET', '/v2/bootstrap')).snapshot, checkpoint);
    assert.deepEqual(await call(phone1, 'GET', '/v2/snapshot'), checkpoint);
  }
  // Another checkpoint at the same height still replaces nothing, also while the committed object is good.
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'worker-repair-other')),
    { stored: false });
  assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', checkpoint), { stored: false });
  assert.deepEqual((await call(phone1, 'GET', '/v2/bootstrap')).snapshot, checkpoint);
});

test('a recovery retry after two ordinary membership writes is answered as done only once their checkpoint is stored (P2)', async (t) => {
  const instance = await start();
  t.after(instance.close);
  const { call } = await initialized(instance);
  const { desktop, phone1, phone2, recovery } = w.k;
  assert.deepEqual(await instance.update({ ...entitlement, revision: 2, plan: 'cloud-plus' }), { ok: true, applied: true });
  const record = w.restorePhone2;
  const revoke = revokeRecord({ vault, prev: record, index: 5, newEpoch: 2, signerKey: phone2, device: phone1.device,
    remaining: [desktop, recovery, phone2], newVaultKey: w.K[2] });
  const checkpoint = snapshotOf(w, 'phone2', 5, 2, 5, {}, [], 'worker-recovery-retry');
  assert.equal((await call(recovery, 'POST', '/v2/members', record)).seq, 4);
  assert.equal((await call(phone2, 'POST', '/v2/members', revoke)).seq, 5);
  assert.equal((await call(recovery, 'POST', '/v2/recover', { record, revoke, checkpoint }, { status: 409 })).error,
    'SNAPSHOT_REQUIRED');
  assert.equal((await call(phone2, 'GET', '/v2/bootstrap')).snapshot, null);
  assert.deepEqual(await call(phone2, 'PUT', '/v2/snapshot', checkpoint), { stored: true });
  assert.deepEqual(await call(recovery, 'POST', '/v2/recover', { record, revoke, checkpoint }), { seq: 5, epoch: 2, duplicate: true });
});

// Fix round 2 (review-notes/astra-recheck-stack-cd3b26d7.md), P3 "the bootstrap estimate is too loose near the limit":
// the Worker admits a checkpoint whose widest bootstrap body (SPEC 8.5) is exactly its limit and refuses it a byte over.
// The same Worker with the bootstrap limit at `bytes` instead of 48 MiB. Only this test bundle changes.
const bootstrapLimited = (bytes) => build({
  entryPoints: [fileURLToPath(new URL('index.mjs', import.meta.url))],
  bundle: true,
  format: 'esm',
  platform: 'neutral',
  external: ['cloudflare:*', 'node:*'],
  write: false,
  plugins: [{
    name: 'bootstrap-limit',
    setup(builder) {
      builder.onLoad({ filter: /[\\/]protocol[\\/]src[\\/]refhub\.mjs$/ }, async ({ path }) => {
        const source = await readFile(path, 'utf8');
        const contents = source.replace('export const MAX_BOOTSTRAP_BYTES = 48 * 1024 * 1024;',
          `export const MAX_BOOTSTRAP_BYTES = ${bytes};`);
        if (contents === source) throw new Error('refhub.mjs no longer declares MAX_BOOTSTRAP_BYTES = 48 MiB');
        return { contents, loader: 'js', resolveDir: dirname(path) };
      });
    },
  }],
});

test('a checkpoint whose widest bootstrap body is exactly the limit is stored, and one a byte over is refused with TOO_LARGE and nothing is stored (P2, P3)', async () => {
  const { desktop, phone1, recovery } = w.k;
  // 200 pins with addresses and titles that do not compress: about 57 KB sealed.
  const unique = (i, tag) => sha256(Buffer.from(tag + i)).toString('hex');
  const big = cmd('big', [profile('prof'), space('home', 'prof'), ...Array.from({ length: 200 }, (_, i) =>
    pin('pin-' + i, 'home', 'https://example.com/' + unique(i, 'address '), unique(i, 'title '), 'a' + String(i).padStart(4, '0')))]);
  const large = snapshotOf(w, 'desktop', 3, 1, 3, {}, [{ command: big, device: desktop.device, seq: 1 }], 'worker-too-large');
  assert.ok(Buffer.byteLength(encode(large)) > 16 * 1024);
  // The bootstrap bodies on the wire, and the widest each can grow to with no further check: head to 2^53 - 1 and
  // compactedThrough to `after`.
  const wire = async (instance, key) => {
    const target = scoped('/v2/bootstrap');
    const { init } = makeRequest(key, 'GET', target);
    const response = await instance.fetch(target, init);
    assert.equal(response.status, 200);
    return Buffer.from(await response.arrayBuffer());
  };
  const measured = await start();
  let limit;
  try {
    const { call } = await initialized(measured);
    assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', large), { stored: true });
    const widest = [];
    for (const key of [desktop, phone1, recovery]) {
      const body = await wire(measured, key);
      const answer = JSON.parse(body);
      assert.equal(Buffer.byteLength(JSON.stringify(answer)), body.length);
      assert.equal(answer.v, undefined);
      widest.push(Buffer.byteLength(JSON.stringify({ ...answer, head: Number.MAX_SAFE_INTEGER, compactedThrough: answer.after })));
    }
    limit = Math.max(...widest);
  } finally {
    await measured.close();
  }
  const exact = await start(undefined, origin, bootstrapLimited(limit));
  try {
    const { call } = await initialized(exact);
    assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', large), { stored: true });
    assert.deepEqual((await call(phone1, 'GET', '/v2/bootstrap')).snapshot, large);
  } finally {
    await exact.close();
  }
  const over = await start(undefined, origin, bootstrapLimited(limit - 1));
  try {
    const { call } = await initialized(over);
    const statusBefore = await call(phone1, 'GET', '/v2/status');
    assert.equal((await call(desktop, 'PUT', '/v2/snapshot', large, { status: 413 })).error, 'TOO_LARGE');
    assert.equal((await call(phone1, 'GET', '/v2/bootstrap')).snapshot, null);
    assert.equal((await call(phone1, 'GET', '/v2/status')).bytes, statusBefore.bytes);
    const small = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'worker-fits');
    assert.deepEqual(await call(desktop, 'PUT', '/v2/snapshot', small), { stored: true });
    assert.deepEqual((await call(phone1, 'GET', '/v2/bootstrap')).snapshot, small);
  } finally {
    await over.close();
  }
});

test('the handover answer carries its version (P3)', async (t) => {
  const instance = await start();
  t.after(instance.close);
  const { call } = await initialized(instance);
  assert.deepEqual(await call(w.k.phone1, 'GET', '/v2/handover'),
    { v: 2, moves: [], membership: [w.create, w.addRecovery, w.addPhone1] });
});

test('every unsigned answer of the Worker uses a declared error code with its declared status (P3)', async () => {
  const { ERRORS } = await import('../../protocol/src/transport.mjs');
  let answers = 0;
  for (const file of ['index.mjs', 'vault.mjs', 'transport.mjs', 'hosting.mjs']) {
    const source = await readFile(fileURLToPath(new URL(file, import.meta.url)), 'utf8');
    for (const [, status, code] of source.matchAll(/unsigned\((\d+), '([A-Z_]+)'/g)) {
      answers++;
      assert.equal(ERRORS[code]?.status, Number(status), `${file}: unsigned(${status}, '${code}')`);
    }
  }
  assert.ok(answers > 10, `only ${answers} unsigned answers were found`);
});

// Fix round 2 (review-notes/astra-recheck-stack-cd3b26d7.md), P2 "an exact recovery retry reports success while
// bootstrap stays broken", and P3 "the recovery adapters disagree on an incomplete retry" (cloud.test.mjs has the same).
test('an exact recovery retry repairs its checkpoint\'s missing or bad object before it is answered as done, and never replaces a newer checkpoint', async (t) => {
  const instance = await start();
  t.after(instance.close);
  const { call } = await initialized(instance);
  const { desktop, phone1, phone2, recovery } = w.k;
  const record = w.restorePhone2;
  const revoke = revokeRecord({ vault, prev: record, index: 5, newEpoch: 2, signerKey: phone2, device: phone1.device,
    remaining: [desktop, recovery, phone2], newVaultKey: w.K[2] });
  const checkpoint = snapshotOf(w, 'phone2', 5, 2, 5, {}, [], 'worker-recovery-repair');
  const bucket = await instance.mf.getR2Bucket('FILES', 'crescent-sync');
  const objectsOf = async (snapshot) => {
    const hash = sha256(Buffer.from(encode(snapshot))).toString('hex');
    return (await bucket.list()).objects.map((object) => object.key).filter((name) => name.endsWith('/' + hash));
  };
  // The plan lapses, and the Recovery Kit replaces the lost phone; the answer is lost.
  assert.deepEqual(await instance.update({ ...entitlement, revision: 2, state: 'lapsed' }), { ok: true, applied: true });
  assert.deepEqual(await call(recovery, 'POST', '/v2/recover', { record, revoke, checkpoint }), { seq: 5, epoch: 2 });
  // A retry without its checkpoint is refused, as the first call would be (P3).
  assert.equal((await call(recovery, 'POST', '/v2/recover', { record, revoke }, { status: 400 })).error, 'BAD_SNAPSHOT');
  for (const damage of [(object) => bucket.delete(object), (object) => bucket.put(object, Buffer.from('damaged'))]) {
    const [object] = await objectsOf(checkpoint);
    await damage(object);
    assert.equal((await call(phone2, 'GET', '/v2/bootstrap', undefined, { status: 503 })).error, 'UNAVAILABLE');
    // While lapsed, the replacement cannot put the checkpoint back itself (it has no booked export).
    assert.equal((await call(phone2, 'PUT', '/v2/snapshot', checkpoint, { status: 403 })).error, 'ENTITLEMENT_INACTIVE');
    // The identical retry: answered as done only once the reference names a good copy of the same bytes.
    assert.deepEqual(await call(recovery, 'POST', '/v2/recover', { record, revoke, checkpoint }), { seq: 5, epoch: 2, duplicate: true });
    assert.deepEqual((await call(phone2, 'GET', '/v2/bootstrap')).snapshot, checkpoint);
    assert.deepEqual(await call(phone2, 'GET', '/v2/snapshot'), checkpoint);
  }
  // A newer checkpoint covers the revocation. Its object goes missing: the recovery retry is answered as done and
  // replaces nothing (it holds other bytes); the newer checkpoint's own exact retry repairs it.
  assert.deepEqual(await instance.update({ ...entitlement, revision: 3 }), { ok: true, applied: true });
  const [command] = commands().p;
  assert.deepEqual(await call(phone2, 'POST', '/v2/ops', seal(w, 'phone2', 2, 1, command)), { seq: 6, duplicate: false });
  const newer = snapshotOf(w, 'phone2', 6, 2, 5, { [phone2.device]: 1 }, [{ command, device: phone2.device, seq: 6 }],
    'worker-recovery-newer');
  assert.deepEqual(await call(phone2, 'PUT', '/v2/snapshot', newer), { stored: true });
  const [newerObject] = await objectsOf(newer);
  await bucket.delete(newerObject);
  const before = (await objectsOf(checkpoint)).length;
  assert.deepEqual(await call(recovery, 'POST', '/v2/recover', { record, revoke, checkpoint }), { seq: 5, epoch: 2, duplicate: true });
  assert.equal((await objectsOf(checkpoint)).length, before);
  assert.equal((await call(phone2, 'GET', '/v2/bootstrap', undefined, { status: 503 })).error, 'UNAVAILABLE');
  assert.deepEqual(await call(phone2, 'PUT', '/v2/snapshot', newer), { stored: false });
  assert.deepEqual((await call(phone2, 'GET', '/v2/bootstrap')).snapshot, newer);
});
