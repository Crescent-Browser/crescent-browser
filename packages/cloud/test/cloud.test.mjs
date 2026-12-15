// Copyright 2026 Crescent Authors. MIT License.
import test from 'node:test';
import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { DatabaseSync } from 'node:sqlite';
import { Worker } from 'node:worker_threads';
import { createCloudService } from '../cloud.mjs';
import { PLANS } from '../plans.mjs';
import { SqliteHub } from '../../hub/hub.mjs';
import { encode } from '../../protocol/src/cjson.mjs';
import { addRecord, createRecord, revokeRecord } from '../../protocol/src/membership.mjs';
import { key } from '../../protocol/scripts/vectors/fixtures.mjs';
import { commands, seal, snapshotOf, world } from '../../protocol/scripts/vectors/world.mjs';

const accountId = 'account-1';
const status = { revision: 1, plan: 'cloud', interval: 'month', state: 'active', paidThrough: 10_000 };
const writeError = (error) => ({ ok: false, error });
const w = world();
const actor = (name, account = accountId) => ({ accountId: account, device: w.k[name].device });
const dbHash = (id) => createHash('sha256').update(id).digest('hex');

function setup(t) {
  const directory = mkdtempSync(join(tmpdir(), 'crescent-cloud-'));
  t.after(() => rmSync(directory, { recursive: true, force: true }));
  let now = 1_000;
  // This stands in for verified app sessions and signed device requests. Caller-controlled fields never become identities.
  const contexts = new Map();
  const service = createCloudService({
    directory, clock: () => now, authenticate: (context) => contexts.get(context),
  });
  const request = (identity, operation, input) => {
    const context = {};
    contexts.set(context, identity);
    return service.request(context, operation, input).finally(() => contexts.delete(context));
  };
  const file = join(directory, `${dbHash(accountId)}.sqlite`);
  const inspect = (fn) => {
    const db = new DatabaseSync(file);
    try { return fn(db); } finally { db.close(); }
  };
  return { service, request, inspect, directory, file, advance: (time) => { now = time; } };
}

async function start({ service, request }, plan = 'cloud', full = true) {
  assert.deepEqual(service.applyVerifiedBillingUpdate(accountId, { ...status, plan }), { ok: true, applied: true });
  assert.equal((await request(actor('desktop'), 'createVault', { record: w.create })).seq, 1);
  assert.equal((await request(actor('desktop'), 'appendMember', { record: w.addRecovery })).seq, 2);
  if (full) assert.equal((await request(actor('desktop'), 'appendMember', { record: w.addPhone1 })).seq, 3);
}

function race(directory, calls) {
  const gate = new Int32Array(new SharedArrayBuffer(4));
  const done = calls.map((call) => new Promise((resolve, reject) => {
    const worker = new Worker(`
      const { parentPort, workerData } = require('node:worker_threads');
      (async () => {
        const { createCloudService } = await import(workerData.module);
        const { directory, gate, call } = workerData;
        const service = createCloudService({ directory, clock: () => 1000, authenticate: () => call.actor });
        Atomics.add(gate, 0, 1);
        Atomics.notify(gate, 0);
        while (Atomics.load(gate, 0) < workerData.count) Atomics.wait(gate, 0, Atomics.load(gate, 0), 100);
        parentPort.postMessage(await service.request(null, call.operation, call.input));
      })().catch((error) => { throw error; });
    `, { eval: true, workerData: { module: new URL('../cloud.mjs', import.meta.url).href, directory, gate, call, count: calls.length } });
    worker.once('message', resolve);
    worker.once('error', reject);
    worker.once('exit', (code) => { if (code !== 0) reject(new Error(`worker exited with ${code}`)); });
  }));
  return Promise.all(done);
}

test('trusted billing is monotonic, expiring and scoped to the verified account', async (t) => {
  const env = setup(t);
  const { service, request, file } = env;
  assert.deepEqual(Object.values(PLANS).map(({ monthlyCents, annualCents, devices, bytes }) =>
    [monthlyCents, annualCents, devices, bytes]), [[199, 1999, 2, 1_000_000_000], [699, 6999, 6, 25_000_000_000]]);
  assert.deepEqual(await service.request(actor('desktop'), 'status'), writeError('UNAUTHORIZED'));
  assert.deepEqual(await request(actor('desktop'), 'createVault', { record: w.create, ...status }), writeError('ENTITLEMENT_INACTIVE'));
  assert.deepEqual(await request(actor('desktop'), 'applyVerifiedBillingUpdate', status), writeError('BAD_REQUEST'));
  assert.throws(() => service.applyVerifiedBillingUpdate(accountId, { ...status, plan: 'free' }), TypeError);
  writeFileSync(file, '');
  assert.deepEqual(await request(actor('desktop'), 'status'), { ok: true, plan: null, state: 'unsubscribed' });
  await start(env, 'cloud-plus');
  assert.throws(() => new SqliteHub(file), { code: 'UNSUPPORTED_SCHEMA_VERSION' });
  assert.deepEqual(await request(actor('desktop', 'account-2'), 'status', { accountId }), { ok: true, plan: null, state: 'unsubscribed' });
  assert.deepEqual(await request(actor('desktop', 'account-2'), 'bootstrap', { accountId }), writeError('ENTITLEMENT_INACTIVE'));
  assert.equal(service.applyVerifiedBillingUpdate(accountId, { ...status, revision: 2 }).applied, true);
  assert.deepEqual(service.applyVerifiedBillingUpdate(accountId, { ...status, plan: 'cloud-plus' }), { ok: true, applied: false });
  assert.deepEqual(service.applyVerifiedBillingUpdate(accountId, { ...status, revision: 2, plan: 'cloud-plus' }), writeError('BILLING_REVISION_CONFLICT'));
  assert.equal((await request(actor('desktop'), 'status')).seatLimit, 2);
  env.advance(status.paidThrough);
  assert.equal((await request(actor('desktop'), 'status')).state, 'lapsed');
  assert.deepEqual(await request(actor('desktop'), 'append', { envelope: seal(w, 'desktop', 1, 1, commands().d[0]) }), writeError('ENTITLEMENT_INACTIVE'));
  assert.equal((await request(actor('recovery'), 'bootstrap')).ok, true);
});

test('one subscription has one vault and concurrent exact enrollments consume one seat', async (t) => {
  const env = setup(t);
  const { directory, request, inspect } = env;
  await start(env, 'cloud', false);
  const append = { actor: actor('desktop'), operation: 'appendMember', input: { record: w.addPhone1 } };
  const results = await race(directory, [append, append]);
  assert.deepEqual(results.map(({ seq }) => seq), [3, 3]);
  assert.equal(results.filter(({ duplicate }) => duplicate).length, 1);
  assert.equal((await request(actor('desktop'), 'status')).seats, 2);
  assert.deepEqual(await request(actor('phone1'), 'appendMember', { record: w.addPhone2 }), writeError('DEVICE_LIMIT'));
  assert.deepEqual(await request(actor('stranger'), 'appendMember', { record: w.addPhone2 }), writeError('UNAUTHORIZED'));
  assert.equal((await request(actor('desktop'), 'bootstrap')).head, 3);
  const other = createRecord({ key: w.k.stranger });
  assert.equal((await request(actor('stranger'), 'createVault', { record: other })).error, 'BAD_MEMBERSHIP');
  assert.deepEqual(inspect((db) => db.prepare('SELECT COUNT(*) AS n FROM records').get().n), 3);
});

test('Cloud Plus admits six seats and refuses the seventh with the signed chain unchanged', async (t) => {
  const env = setup(t);
  const { request } = env;
  await start(env, 'cloud-plus');
  assert.equal((await request(actor('phone1'), 'appendMember', { record: w.addPhone2 })).seq, 4);
  let prev = w.addPhone2;
  for (const name of ['fourth', 'fifth', 'sixth', 'seventh']) {
    const record = addRecord({ vault: w.create.vault, prev, index: prev.index + 1, epoch: 1,
      signerKey: w.k.desktop, publicKey: key(name).publicKey, vaultKey: w.K[1] });
    const reply = await request(actor('desktop'), 'appendMember', { record });
    if (name === 'seventh') assert.deepEqual(reply, writeError('DEVICE_LIMIT'));
    else assert.equal(reply.seq, record.index);
    prev = record;
  }
  assert.equal((await request(actor('desktop'), 'status')).seats, 6);
  assert.equal((await request(actor('desktop'), 'bootstrap')).head, 7);
});

test('usage includes snapshots, sealed files and journal and rolls back the whole rejected write', async (t) => {
  const env = setup(t);
  const { request, inspect, directory } = env;
  await start(env, 'cloud', false);
  const command = commands().d[0];
  const envelope = seal(w, 'desktop', 1, 1, command);
  assert.equal((await request(actor('desktop'), 'append', { envelope })).seq, 3);
  const snapshot = snapshotOf(w, 'desktop', 3, 1, 2, { [w.k.desktop.device]: 1 },
    [{ seq: 3, device: w.k.desktop.device, command }], 'storage');
  assert.equal((await request(actor('desktop'), 'putSnapshot', { snapshot })).stored, true);
  const initial = Buffer.byteLength(encode(envelope)) + Buffer.byteLength(encode(snapshot));
  assert.equal((await request(actor('desktop'), 'status')).bytes, initial);

  // Seed the ledger with the balance of opaque older payloads to exercise a decimal GB boundary without writing a GB fixture.
  const before = PLANS.cloud.bytes - 5;
  inspect((db) => db.prepare('UPDATE hosted_account SET used_bytes = ?').run(before));
  const blob = (text) => ({ hash: createHash('sha256').update(text).digest('hex'), bytes: Buffer.from(text).toString('base64') });
  const files = [blob('abcde'), blob('fghij')];
  const results = await race(directory, files.map((input) => ({ actor: actor('desktop'), operation: 'putBlob', input })));
  assert.equal(results.filter(({ stored }) => stored).length, 1);
  assert.equal(results.filter(({ error }) => error === 'STORAGE_FULL').length, 1);
  const accepted = files[results.findIndex(({ stored }) => stored)];
  assert.deepEqual(await request(actor('desktop'), 'putBlob', accepted), { ok: true, stored: false });
  const second = seal(w, 'desktop', 1, 2, commands().d[1]);
  assert.deepEqual(await request(actor('desktop'), 'append', { envelope: second }), writeError('STORAGE_FULL'));
  assert.equal((await request(actor('desktop'), 'bootstrap')).head, 3);
  assert.equal(inspect((db) => db.prepare('SELECT COUNT(*) AS n FROM receipts').get().n), 1);
  assert.equal((await request(actor('desktop'), 'status')).bytes, PLANS.cloud.bytes);
  assert.equal((await request(actor('desktop'), 'deleteBlob', accepted)).deleted, true);
  assert.equal((await request(actor('desktop'), 'status')).bytes, before);
});

test('downgrade retains enrolled devices, blocks growth over the new caps, and permits signed revocation', async (t) => {
  const env = setup(t);
  const { request, inspect, service } = env;
  await start(env, 'cloud-plus');
  assert.equal((await request(actor('phone1'), 'appendMember', { record: w.addPhone2 })).ok, true);
  inspect((db) => db.prepare('UPDATE hosted_account SET used_bytes = ?').run(PLANS.cloud.bytes + 100));
  service.applyVerifiedBillingUpdate(accountId, { ...status, revision: 2 });
  assert.equal((await request(actor('desktop'), 'status')).seats, 3);
  assert.equal((await request(actor('phone2'), 'bootstrap')).ok, true);
  assert.deepEqual(await request(actor('desktop'), 'append', { envelope: seal(w, 'desktop', 1, 1, commands().d[0]) }), writeError('STORAGE_FULL'));
  assert.equal((await request(actor('desktop'), 'appendMember', { record: w.revokePhone1 })).ok, true);
  assert.equal((await request(actor('desktop'), 'status')).seats, 2);
  assert.equal((await request(actor('phone1'), 'bootstrap')).error, 'DEVICE_REVOKED');
});

test('a lapsed account replaces a lost seat with a signed checkpoint without opening general writes', async (t) => {
  const env = setup(t);
  const { request, inspect } = env;
  await start(env);
  const bytes = Buffer.from('sealed file');
  const hash = createHash('sha256').update(bytes).digest('hex');
  assert.equal((await request(actor('desktop'), 'putBlob', { hash, bytes: bytes.toString('base64') })).stored, true);
  env.advance(status.paidThrough);
  const before = inspect((db) => db.prepare('SELECT * FROM last_seen ORDER BY device').all());
  assert.equal((await request(actor('recovery'), 'pull', { after: 0 })).head, 3);
  assert.deepEqual(inspect((db) => db.prepare('SELECT * FROM last_seen ORDER BY device').all()), before);
  assert.equal((await request(actor('desktop'), 'getBlob', { hash })).ok, true);
  // No ordinary seat is added while lapsed (before the seat count is even looked at): a lost member is replaced with the
  // Recovery Kit instead, below.
  assert.deepEqual(await request(actor('phone1'), 'appendMember', { record: w.addPhone2 }), writeError('ENTITLEMENT_INACTIVE'));
  assert.equal((await request(actor('desktop'), 'appendMember', { record: w.addPhone1 })).duplicate, true);

  const record = w.restorePhone2;
  const revoke = revokeRecord({ vault: w.create.vault, prev: record, index: 5, newEpoch: 2, signerKey: w.k.phone2,
    device: w.k.phone1.device, remaining: [w.k.desktop, w.k.recovery, w.k.phone2], newVaultKey: w.K[2] });
  const checkpoint = snapshotOf(w, 'phone2', 5, 2, 5, {}, [], 'lapsed-restore');
  const input = { record, revoke, checkpoint };
  assert.deepEqual(await request(actor('desktop'), 'replaceDevice', input), writeError('UNAUTHORIZED'));
  // Signed by the new device, but not at the revocation's seq. (An edited checkpoint fails its signature first: BAD_SIGNATURE.)
  const invalid = snapshotOf(w, 'phone2', 6, 2, 5, {}, [], 'lapsed-restore-invalid');
  assert.equal((await request(actor('recovery'), 'replaceDevice', { ...input, checkpoint: invalid })).error, 'BAD_SNAPSHOT');
  assert.equal((await request(actor('recovery'), 'replaceDevice', { ...input, checkpoint: { ...checkpoint, upTo: 6 } })).error, 'BAD_SIGNATURE');
  assert.equal((await request(actor('recovery'), 'bootstrap')).head, 3);
  assert.equal((await request(actor('recovery'), 'replaceDevice', input)).seq, 5);
  assert.equal((await request(actor('recovery'), 'replaceDevice', input)).duplicate, true);
  assert.equal((await request(actor('desktop'), 'status')).seats, 2);
  assert.equal((await request(actor('phone2'), 'bootstrap')).snapshot.upTo, 5);
  assert.equal((await request(actor('phone1'), 'getBlob', { hash })).error, 'DEVICE_REVOKED');
  assert.equal((await request(actor('phone2'), 'getBlob', { hash })).bytes, bytes.toString('base64'));
  assert.deepEqual(await request(actor('phone2'), 'putBlob', { hash, bytes: bytes.toString('base64') }), writeError('ENTITLEMENT_INACTIVE'));
  assert.equal((await request(actor('phone2'), 'deleteBlob', { hash })).deleted, true);
  assert.equal((await request(actor('desktop'), 'status')).bytes, Buffer.byteLength(encode(checkpoint)));
});

test('recovery rotates from an epoch without a snapshot and a subsequent checkpoint replaces accounting', async (t) => {
  const env = setup(t);
  const { service, request, inspect } = env;
  await start(env, 'cloud-plus');
  assert.equal((await request(actor('phone1'), 'appendMember', { record: w.addPhone2 })).ok, true);
  const command = commands().d[0];
  const envelope = seal(w, 'desktop', 1, 1, command);
  assert.equal((await request(actor('desktop'), 'append', { envelope })).seq, 5);
  const changes = [{ seq: 5, device: w.k.desktop.device, command }];
  const older = snapshotOf(w, 'desktop', 5, 1, 4, { [w.k.desktop.device]: 1 }, changes, 'before-rotation');
  assert.equal((await request(actor('desktop'), 'putSnapshot', { snapshot: older })).stored, true);

  env.advance(status.paidThrough);
  assert.equal((await request(actor('desktop'), 'appendMember', { record: w.revokePhone1 })).seq, 6);
  const { k, K } = w;
  const record = addRecord({ vault: w.create.vault, prev: w.revokePhone1, index: 6, epoch: 2,
    signerKey: k.recovery, publicKey: k.stranger.publicKey, vaultKey: K[2] });
  const revoke = revokeRecord({ vault: w.create.vault, prev: record, index: 7, newEpoch: 3,
    signerKey: k.stranger, device: k.desktop.device, remaining: [k.phone2, k.recovery, k.stranger], newVaultKey: K[3] });
  const checkpoint = snapshotOf(w, 'stranger', 8, 3, 7, {}, changes, 'checkpoint-rotation');
  const badRevoke = revokeRecord({ vault: w.create.vault, prev: record, index: 7, newEpoch: 3,
    signerKey: k.stranger, device: k.recovery.device, remaining: [k.phone2, k.desktop, k.stranger], newVaultKey: K[3] });
  assert.deepEqual(await request(actor('recovery'), 'replaceDevice', { record, revoke: badRevoke, checkpoint }), writeError('UNAUTHORIZED'));
  const oldBytes = (await request(actor('recovery'), 'status')).bytes;
  assert.equal((await request(actor('recovery'), 'replaceDevice', { record, revoke, checkpoint: { ...checkpoint, signature: older.signature } })).error, 'BAD_SIGNATURE');
  assert.equal((await request(actor('recovery'), 'bootstrap')).head, 6);
  assert.equal((await request(actor('recovery'), 'status')).bytes, oldBytes);
  assert.equal((await request(actor('recovery'), 'replaceDevice', { record, revoke, checkpoint })).seq, 8);
  assert.equal((await request(actor('stranger'), 'bootstrap')).snapshot.upTo, 8);
  assert.deepEqual(await request(actor('desktop'), 'createVault', { record: w.create }), writeError('DEVICE_REVOKED'));
  const journalBytes = Buffer.byteLength(encode(envelope));
  const snapshotBytes = Buffer.byteLength(encode(checkpoint));
  assert.equal((await request(actor('recovery'), 'status')).bytes, journalBytes + snapshotBytes);
  service.applyVerifiedBillingUpdate(accountId, { ...status, plan: 'cloud-plus', revision: 2, paidThrough: 100_000 });
  for (const name of ['phone2', 'stranger']) assert.equal((await request(actor(name), 'ack', { seq: 8 })).ok, true);
  assert.equal(service.compactAccount(accountId).compactedThrough, 8);
  assert.equal((await request(actor('recovery'), 'status')).bytes, snapshotBytes);
  assert.equal(inspect((db) => db.prepare('SELECT COUNT(*) AS n FROM receipts').get().n), 0);
});

// Astra review of #335-#344, P2 "two separate membership writes can be mistaken for a completed recovery".
test('a recovery retry is answered as done only once a checkpoint covering its revocation is stored', async (t) => {
  const env = setup(t);
  const { request } = env;
  await start(env, 'cloud-plus');
  // With a free seat, the Kit's add and the replacement's revocation arrive as two ordinary membership writes, and the
  // rotated checkpoint never does.
  const record = w.restorePhone2;
  const revoke = revokeRecord({ vault: w.create.vault, prev: record, index: 5, newEpoch: 2, signerKey: w.k.phone2,
    device: w.k.phone1.device, remaining: [w.k.desktop, w.k.recovery, w.k.phone2], newVaultKey: w.K[2] });
  const checkpoint = snapshotOf(w, 'phone2', 5, 2, 5, {}, [], 'recovery-retry');
  assert.equal((await request(actor('recovery'), 'appendMember', { record })).seq, 4);
  assert.equal((await request(actor('phone2'), 'appendMember', { record: revoke })).seq, 5);
  // The same records with the checkpoint, through the recovery call: not done, since no checkpoint of epoch 2 is stored.
  assert.deepEqual(await request(actor('recovery'), 'replaceDevice', { record, revoke, checkpoint }), writeError('SNAPSHOT_REQUIRED'));
  assert.equal((await request(actor('phone2'), 'bootstrap')).snapshot, null);
  // Once the replacement stores its checkpoint, the same retry is answered as done.
  assert.equal((await request(actor('phone2'), 'putSnapshot', { snapshot: checkpoint })).stored, true);
  assert.deepEqual(await request(actor('recovery'), 'replaceDevice', { record, revoke, checkpoint }),
    { ok: true, seq: 5, epoch: 2, duplicate: true });
  // A retry whose revocation is not the one stored is refused.
  const other = revokeRecord({ vault: w.create.vault, prev: record, index: 5, newEpoch: 2, signerKey: w.k.phone2,
    device: w.k.desktop.device, remaining: [w.k.phone1, w.k.recovery, w.k.phone2], newVaultKey: w.K[2] });
  assert.deepEqual(await request(actor('recovery'), 'replaceDevice', { record, revoke: other, checkpoint }), writeError('BAD_MEMBERSHIP'));
});

// Fix round 2 of the stack review (review-notes/astra-recheck-stack-cd3b26d7.md), P3 "the recovery adapters disagree on
// an incomplete retry". The Worker gives the same answers (worker.test.mjs, the exact recovery retry).
test('a recovery retry checks the shape and signer of its checkpoint (refused without one, or with one the new device did not sign), then confirms only what is stored', async (t) => {
  const env = setup(t);
  const { request } = env;
  await start(env);
  const record = w.restorePhone2;
  const revoke = revokeRecord({ vault: w.create.vault, prev: record, index: 5, newEpoch: 2, signerKey: w.k.phone2,
    device: w.k.phone1.device, remaining: [w.k.desktop, w.k.recovery, w.k.phone2], newVaultKey: w.K[2] });
  const checkpoint = snapshotOf(w, 'phone2', 5, 2, 5, {}, [], 'incomplete-retry');
  assert.equal((await request(actor('recovery'), 'replaceDevice', { record, revoke, checkpoint })).seq, 5);
  // The same add and revocation again, without the checkpoint, with an edited one, and with one another device signed.
  assert.deepEqual(await request(actor('recovery'), 'replaceDevice', { record, revoke }), writeError('BAD_SNAPSHOT'));
  assert.deepEqual(await request(actor('recovery'), 'replaceDevice', { record, revoke, checkpoint: { ...checkpoint, upTo: 6 } }),
    writeError('BAD_SIGNATURE'));
  assert.deepEqual(await request(actor('recovery'), 'replaceDevice', { record, revoke,
    checkpoint: snapshotOf(w, 'desktop', 5, 2, 5, {}, [], 'incomplete-retry-other') }), writeError('BAD_SIGNATURE'));
  // The exact retry is still answered as done.
  assert.deepEqual(await request(actor('recovery'), 'replaceDevice', { record, revoke, checkpoint }),
    { ok: true, seq: 5, epoch: 2, duplicate: true });
  // A retry confirms what is stored, not the checkpoint it carries: one the new device signed at another height is
  // answered as done too, and the stored checkpoint stays the first call's (README, re-check 2 P3).
  const elsewhere = snapshotOf(w, 'phone2', 6, 2, 5, {}, [], 'incomplete-retry-height');
  assert.deepEqual(await request(actor('recovery'), 'replaceDevice', { record, revoke, checkpoint: elsewhere }),
    { ok: true, seq: 5, epoch: 2, duplicate: true });
  const after = await request(actor('phone2'), 'bootstrap', { after: 0 });
  assert.equal(after.snapshot?.upTo, 5, JSON.stringify(after.snapshot && { upTo: after.snapshot.upTo }));
});
