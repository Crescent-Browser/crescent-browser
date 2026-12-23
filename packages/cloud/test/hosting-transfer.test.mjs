// Copyright 2026 Crescent Authors. MIT License.
import assert from 'node:assert/strict';
import { copyFileSync, mkdtempSync, rmSync } from 'node:fs';
import { DatabaseSync } from 'node:sqlite';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import test from 'node:test';
import { SqliteHub } from '../../hub/hub.mjs';
import { PAUSE_MS } from '../../hub/sql-hosting.mjs';
import { b64 } from '../../protocol/src/b64.mjs';
import { encode } from '../../protocol/src/cjson.mjs';
import { sha256 } from '../../protocol/src/crypto.mjs';
import { uuid4 } from '../../protocol/src/ids.mjs';
import { sealSnapshot } from '../../protocol/src/envelope.mjs';
import { addRecord, createRecord, revokeRecord } from '../../protocol/src/membership.mjs';
import { newState, serializeState } from '../../protocol/src/model.mjs';
import {
  acceptHostingTransfer, authorizeHostingTransfer, followHostingReceipts, hostingTransferHash, offerHostingTransfer,
  readyHostingTransfer, refuseHostingTransfer, switchHostingTransfer, verifyHostingReceipt, verifyHostingReceiptAuthorities,
  verifyHostingRefusal,
} from '../../protocol/src/hosting-transfer.mjs';
import { fixedNonce, key, label } from '../../protocol/scripts/vectors/fixtures.mjs';
import { commands, seal, snapshotOf, world } from '../../protocol/scripts/vectors/world.mjs';
import { createCloudService } from '../cloud.mjs';
import { PLANS } from '../plans.mjs';

const w = world();
const { desktop, phone1, recovery } = w.k;
const cloudKey = key('cloud-response-only');
const accountId = 'test-account';
const member = [w.create, w.addRecovery, w.addPhone1];
const now = 5_000;
const entitlement = { revision: 1, plan: 'cloud', interval: 'month', state: 'active', paidThrough: now + 10_000 };
const blob = Buffer.from('synthetic sealed file');
const blobHash = sha256(blob).toString('hex');
const extra = Buffer.from('second synthetic sealed file');
const extraHash = sha256(extra).toString('hex');
const inventory = (...entries) => entries.map(([hash, bytes]) => ({ hash, bytes: bytes.length }))
  .sort((a, b) => a.hash < b.hash ? -1 : 1);

function setup(t, { clock = () => now } = {}) {
  const directory = mkdtempSync(join(tmpdir(), 'crescent-hosting-transfer-'));
  t.after(() => rmSync(directory, { recursive: true, force: true }));
  const local = (call) => {
    const hub = new SqliteHub(join(directory, 'personal.sqlite'));
    try { return call(hub); } finally { hub.close(); }
  };
  // This test identity is injected at the same boundary as the existing hosted policy tests.
  // The hosted reference still checks membership consent, pins, quota and the writer fence.
  const cloud = () => createCloudService({
    directory: join(directory, 'cloud'),
    authenticate: (credentials) => credentials,
    hostingAuthority: () => ({ hubKey: cloudKey, peerKey: desktop.publicKey }),
    clock,
  });
  const hosted = (operation, input, who = desktop) => cloud().request({ accountId, device: who.device }, operation, input);
  const hostedTransfer = (operation, input, who = desktop) => cloud().hostingTransfer({ accountId, device: who.device }, operation, input);
  const localTransfer = (operation, input, who = desktop) => local((hub) => hub.hostingTransfer(operation, input, {
    hubKey: desktop, peerKey: cloudKey.publicKey, device: who.device,
  }, now));
  return { local, cloud, hosted, hostedTransfer, localTransfer, directory };
}

function initial({ local, cloud }) {
  cloud().applyVerifiedBillingUpdate(accountId, entitlement);
  const first = commands().d[0];
  const envelope = seal(w, 'desktop', 1, 1, first);
  const checkpoint = snapshotOf(w, 'desktop', 4, 1, 3, { [desktop.device]: 1 },
    [{ command: first, device: desktop.device, seq: 4 }], 'hosting-move');
  local((hub) => {
    assert.equal(hub.createVault(w.create, now).ok, true);
    assert.equal(hub.appendMember(w.addRecovery, now).ok, true);
    assert.equal(hub.appendMember(w.addPhone1, now).ok, true);
    assert.equal(hub.append(envelope, now).seq, 4);
    assert.equal(hub.putSnapshot(checkpoint, now).stored, true);
    assert.equal(hub.putBlob(desktop.device, blobHash, blob.toString('base64'), now).stored, true);
  });
  return { first, checkpoint, envelope };
}

test('personal to hosted and back preserves authority, ciphertext, full membership and an offline outbox across reopen', async (t) => {
  const setupResult = setup(t);
  const { local, cloud, hosted, hostedTransfer, localTransfer } = setupResult;
  const { first, checkpoint, envelope } = initial(setupResult);
  const intent = authorizeHostingTransfer({
    source: desktop.publicKey, destination: cloudKey.publicKey, member: desktop.device, memberKey: desktop,
    moveId: uuid4(), membership: member, checkpoint, files: inventory([blobHash, blob]),
  });
  const { moveId } = intent.payload;
  const { offer } = localTransfer('freeze', { intent });
  assert.equal(localTransfer('status', {}).state.phase, 'frozen');
  assert.deepEqual(localTransfer('freeze', { intent }).offer, offer);
  const queued = seal(w, 'phone1', 1, 1, commands().p[0]);
  assert.equal(local((hub) => hub.append(queued, now)).error, 'MOVE_IN_PROGRESS');
  assert.equal(local((hub) => hub.deleteBlob(phone1.device, blobHash, now)).error, 'MOVE_IN_PROGRESS');
  assert.equal(local((hub) => hub.ack(phone1.device, 4, now)).error, 'MOVE_IN_PROGRESS');
  assert.equal(local((hub) => hub.bootstrap(phone1.device, now)).head, 4);
  assert.equal(local((hub) => hub.getBlob(phone1.device, blobHash)).bytes, blob.toString('base64'));

  const incoming = { offer, membership: member, checkpoint };
  assert.equal((await hostedTransfer('prepare', { ...incoming, offer: { ...offer, sourceSignature: offer.memberSignature } })).error,
    'BAD_HOSTING_TRANSFER');
  assert.equal((await hostedTransfer('prepare', incoming)).staged, true);
  assert.equal((await hostedTransfer('prepare', incoming)).staged, true);
  assert.equal((await hostedTransfer('status', {})).state.phase, 'staged');
  assert.equal((await hosted('createVault', { record: w.create })).error, 'MOVE_IN_PROGRESS');
  assert.equal((await hosted('append', { envelope: queued }, phone1)).error, 'MOVE_IN_PROGRESS');
  assert.equal((await hostedTransfer('stage', { moveId, hash: blobHash, bytes: blob }, phone1)).error, 'UNAUTHORIZED');
  assert.equal((await hostedTransfer('activate', { moveId })).error, 'BAD_HOSTING_TRANSFER');
  assert.equal((await hostedTransfer('stage', { moveId, hash: blobHash, bytes: extra })).error, 'BLOB_MISMATCH');
  assert.equal((await hostedTransfer('stage', { moveId, hash: blobHash, bytes: blob })).stored, true);
  assert.equal((await hostedTransfer('stage', { moveId, hash: blobHash, bytes: blob })).stored, false);

  // An entitlement lapse between copying and activation cannot make a second writer.
  cloud().applyVerifiedBillingUpdate(accountId, { ...entitlement, revision: 2, state: 'lapsed' });
  assert.equal((await hostedTransfer('activate', { moveId })).error, 'ENTITLEMENT_INACTIVE');
  assert.equal(local((hub) => hub.append(queued, now)).error, 'MOVE_IN_PROGRESS');
  cloud().applyVerifiedBillingUpdate(accountId, { ...entitlement, revision: 3 });
  const { receipt } = await hostedTransfer('activate', { moveId });
  assert.deepEqual((await hostedTransfer('activate', { moveId })).receipt, receipt);
  assert.equal(verifyHostingReceipt(receipt, member, { source: desktop.publicKey, destination: cloudKey.publicKey }).index, 1);
  assert.equal(localTransfer('complete', { receipt: { ...receipt, destinationSignature: receipt.sourceSignature } }).error,
    'BAD_HOSTING_TRANSFER');
  assert.equal(local((hub) => hub.append(queued, now)).error, 'MOVE_IN_PROGRESS');
  assert.equal(localTransfer('complete', { receipt }).ok, true);
  assert.equal(localTransfer('complete', { receipt }).ok, true);
  assert.equal(local((hub) => hub.append(queued, now)).error, 'HUB_MOVED');
  assert.deepEqual((await hosted('bootstrap', {}, recovery)).membership, member);
  assert.equal((await hosted('getBlob', { hash: blobHash }, phone1)).bytes, blob.toString('base64'));
  assert.equal((await hosted('append', { envelope })).duplicate, true);
  assert.equal((await hosted('append', { envelope: queued }, phone1)).seq, 5);
  assert.equal((await hosted('putBlob', { hash: extraHash, bytes: extra.toString('base64') })).stored, true);

  const second = snapshotOf(w, 'desktop', 5, 1, 3, { [desktop.device]: 1, [phone1.device]: 1 }, [
    { command: first, device: desktop.device, seq: 4 },
    { command: commands().p[0], device: phone1.device, seq: 5 },
  ], 'hosting-return');
  assert.equal((await hosted('putSnapshot', { snapshot: second })).stored, true);
  const reverse = authorizeHostingTransfer({
    source: cloudKey.publicKey, destination: desktop.publicKey, member: desktop.device, memberKey: desktop,
    moveId: uuid4(), previous: { index: 1, hash: hostingTransferHash(receipt) },
    membership: member, checkpoint: second, files: inventory([blobHash, blob], [extraHash, extra]),
  });
  // Move home, Cloud signs last: the computer copies while Cloud still serves, and Cloud signs nothing before the switch.
  const reverseId = reverse.payload.moveId;
  assert.equal(localTransfer('receive', { moveId: reverseId }).ok, true);
  assert.equal(localTransfer('stage', { moveId: reverseId, hash: extraHash, bytes: extra }).stored, true);
  assert.equal(local((hub) => hub.append(queued, now)).error, 'MOVE_IN_PROGRESS');
  // Cloud pauses only the move home the accounts service booked.
  assert.equal((await hostedTransfer('pause', { intent: reverse })).error, 'NOT_FOUND');
  assert.equal(cloud().prepareTransfer(accountId, { vault: w.create.vault, moveId: reverseId, direction: 'to-personal',
    member: desktop.device, destination: b64(desktop.publicKey) }).ok, true);
  assert.deepEqual(await hostedTransfer('pause', { intent: reverse }), { ok: true, paused: true, deadline: now + PAUSE_MS });
  assert.equal((await hostedTransfer('status', {})).state.phase, 'paused');
  assert.equal((await hosted('putBlob', { hash: blobHash, bytes: blob.toString('base64') })).error, 'MOVE_IN_PROGRESS');
  // Ready is signed only once everything opening needs is installed and verified: here a file is still missing.
  const bundle = { intent: reverse, membership: member, checkpoint: second };
  assert.equal(localTransfer('ready', bundle).error, 'BAD_HOSTING_TRANSFER');
  assert.equal(localTransfer('stage', { moveId: reverseId, hash: blobHash, bytes: blob }).stored, true);
  const { ready } = localTransfer('ready', bundle);
  assert.deepEqual(Object.keys(ready).sort(), ['destinationSignature', 'memberSignature', 'payload']);
  assert.deepEqual(localTransfer('ready', bundle).ready, ready);
  // Installed, closed to writes until the switch.
  assert.equal(local((hub) => hub.append(seal(w, 'phone1', 1, 2, commands().p[1]), now)).error, 'MOVE_IN_PROGRESS');
  assert.equal((await hostedTransfer('switch', { ready: { ...ready, destinationSignature: ready.memberSignature } })).error,
    'BAD_HOSTING_TRANSFER');
  const result = await hostedTransfer('switch', { ready });
  assert.equal(result.ok, true);
  assert.deepEqual((await hostedTransfer('switch', { ready })).receipt, result.receipt);
  // The receipt is the same host.transfer receipt as before, with the computer's signature from its ready.
  assert.deepEqual(Object.keys(result.receipt).sort(), ['destinationSignature', 'memberSignature', 'payload', 'sourceSignature']);
  assert.equal(result.receipt.destinationSignature, ready.destinationSignature);
  assert.equal(verifyHostingReceipt(result.receipt, member, { source: cloudKey.publicKey, destination: desktop.publicKey,
    previous: { index: 1, hash: hostingTransferHash(receipt) } }).index, 2);
  assert.equal(localTransfer('open', { receipt: { ...result.receipt, sourceSignature: ready.memberSignature } }).error,
    'BAD_HOSTING_TRANSFER');
  assert.equal(localTransfer('open', { receipt: result.receipt }).ok, true);
  assert.equal(localTransfer('open', { receipt: result.receipt }).ok, true);
  const following = followHostingReceipts({ receipts: [receipt, result.receipt], membership: member,
    pinned: desktop.publicKey, knownMembership: member, minimumHead: 5 });
  assert.deepEqual(following.hubKey, desktop.publicKey);
  assert.equal(following.index, 2);
  assert.deepEqual(local((hub) => hub.bootstrap(recovery.device, now)).snapshot, second);
  assert.equal(local((hub) => hub.getBlob(phone1.device, extraHash)).bytes, extra.toString('base64'));
  assert.equal((await hosted('deleteBlob', { hash: extraHash })).error, 'HUB_MOVED');
  assert.equal(local((hub) => hub.append(seal(w, 'phone1', 1, 2, commands().p[1]), now)).seq, 6);
  assert.equal(localTransfer('prepare', incoming).error, 'MOVE_IN_PROGRESS');
});

test('a stale checkpoint, same-height divergent membership and missing sealed files cannot switch authority', async (t) => {
  const { local, cloud, hostedTransfer, localTransfer } = setup(t);
  const transfer = { local, cloud };
  const { checkpoint } = initial(transfer);
  const manifest = inventory([blobHash, blob]);
  const unsigned = {
    source: desktop.publicKey, destination: cloudKey.publicKey, member: desktop.device, memberKey: desktop,
    moveId: uuid4(), membership: member, checkpoint, files: manifest,
  };
  const intent = authorizeHostingTransfer(unsigned);
  const stale = authorizeHostingTransfer({ ...unsigned, files: [] });
  assert.equal(localTransfer('freeze', { intent: stale }).error, 'BAD_HOSTING_TRANSFER');
  assert.equal(localTransfer('status', {}).state, null);
  const { offer } = localTransfer('freeze', { intent });
  const alternate = addRecord({ vault: w.create.vault, prev: w.addRecovery, index: 3, epoch: 1, signerKey: desktop,
    publicKey: w.k.stranger.publicKey, vaultKey: w.K[1] });
  assert.equal((await hostedTransfer('prepare', { offer, membership: [w.create, w.addRecovery, alternate], checkpoint })).error,
    'BAD_HOSTING_TRANSFER');
  const changed = snapshotOf(w, 'desktop', 4, 1, 3, {}, [], 'different-checkpoint-same-head');
  assert.equal((await hostedTransfer('prepare', { offer, membership: member, checkpoint: changed })).error, 'BAD_HOSTING_TRANSFER');
  assert.equal((await hostedTransfer('prepare', { offer, membership: member, checkpoint })).ok, true);
  assert.equal((await hostedTransfer('activate', { moveId: intent.payload.moveId })).error, 'BAD_HOSTING_TRANSFER');
});

test('the copy coordinator resumes after a lost staging reply and a lost activation reply', async (t) => {
  const { copyAndSwitchHosting } = await import('../../protocol/src/hosting-copy.mjs');
  const setupResult = setup(t);
  const { local, hosted, hostedTransfer, localTransfer } = setupResult;
  const { checkpoint } = initial(setupResult);
  const intent = authorizeHostingTransfer({
    source: desktop.publicKey, destination: cloudKey.publicKey, member: desktop.device, memberKey: desktop,
    moveId: uuid4(), membership: member, checkpoint, files: inventory([blobHash, blob]),
  });
  const cursors = new Map();
  const progress = { read: (id) => cursors.get(id), write: (id, cursor) => cursors.set(id, cursor) };
  const source = {
    publicKey: desktop.publicKey,
    transfer: localTransfer,
    listBlobs: (after, limit) => local((hub) => hub.listBlobs(desktop.device, after, limit)),
    getBlob(hash) {
      const file = local((hub) => hub.getBlob(desktop.device, hash));
      return file.ok ? { ...file, bytes: Buffer.from(file.bytes, 'base64') } : file;
    },
  };
  const target = (lostAt) => ({
    publicKey: cloudKey.publicKey,
    async transfer(operation, input) {
      const result = await hostedTransfer(operation, input);
      if (operation === lostAt) throw Error('reply lost');
      return result;
    },
  });
  const copy = (lostAt, completionSource = source) => copyAndSwitchHosting({
    source: completionSource, target: target(lostAt), intent, membership: member, checkpoint, progress,
  });
  await assert.rejects(copy('stage'), /reply lost/);
  assert.equal(localTransfer('status', {}).state.phase, 'frozen');
  assert.equal((await hostedTransfer('status', {})).state.phase, 'staged');
  await assert.rejects(copy('activate'), /reply lost/);
  assert.equal((await hostedTransfer('status', {})).state.phase, 'active');
  assert.equal(cursors.get(intent.payload.moveId), blobHash);
  const unavailable = { ...source, transfer(operation, input) {
    if (operation === 'complete') throw Error('old Hub disconnected');
    return source.transfer(operation, input);
  } };
  const pending = await copy(null, unavailable);
  assert.equal(pending.phase, 'complete');
  assert.equal(pending.error, 'UNAVAILABLE');
  assert.equal(pending.receipt.payload.moveId, intent.payload.moveId);
  assert.equal(localTransfer('status', {}).state.phase, 'frozen');
  const completed = await copy(null);
  assert.equal(completed.ok, true);
  assert.equal(localTransfer('status', {}).state.phase, 'moved');
  assert.equal((await hosted('getBlob', { hash: blobHash })).bytes, blob.toString('base64'));
  assert.deepEqual(completed.receipt, pending.receipt);
  assert.deepEqual((await copy(null)).receipt, completed.receipt);
});

test('the copy coordinator rewinds its persisted cursor after activation detects a missing staged prefix', async (t) => {
  const { copyAndSwitchHosting } = await import('../../protocol/src/hosting-copy.mjs');
  const setupResult = setup(t);
  const { local, hosted, hostedTransfer, localTransfer } = setupResult;
  const { checkpoint } = initial(setupResult);
  const intent = authorizeHostingTransfer({
    source: desktop.publicKey, destination: cloudKey.publicKey, member: desktop.device, memberKey: desktop,
    moveId: uuid4(), membership: member, checkpoint, files: inventory([blobHash, blob]),
  });
  const { moveId } = intent.payload;
  const saved = new Map();
  const advances = [];
  const progress = { read: (id) => saved.get(id), write(id, cursor) { advances.push(cursor); saved.set(id, cursor); } };
  const observed = [];
  const source = {
    publicKey: desktop.publicKey,
    transfer: localTransfer,
    listBlobs(after, limit) {
      observed.push(after);
      return local((hub) => hub.listBlobs(desktop.device, after, limit));
    },
    getBlob(hash) {
      const file = local((hub) => hub.getBlob(desktop.device, hash));
      return file.ok ? { ...file, bytes: Buffer.from(file.bytes, 'base64') } : file;
    },
  };
  let simulateLoss = true;
  const target = {
    publicKey: cloudKey.publicKey,
    async transfer(operation, input) {
      if (simulateLoss && operation === 'activate') {
        simulateLoss = false;
        assert.equal(saved.get(moveId), blobHash);
        assert.equal((await hostedTransfer('unstage', { moveId, hash: blobHash })).deleted, true);
      }
      return hostedTransfer(operation, input);
    },
  };
  const copy = () => copyAndSwitchHosting({ source, target, intent, membership: member, checkpoint, progress });
  assert.deepEqual(await copy(), { ok: false, error: 'BAD_HOSTING_TRANSFER', phase: 'activate' });
  assert.equal(saved.get(moveId), '');
  assert.equal(localTransfer('status', {}).state.phase, 'frozen');
  assert.equal((await copy()).ok, true);
  assert.deepEqual(advances, [blobHash, '', blobHash]);
  assert.deepEqual(observed, ['', '']);
  assert.equal((await hosted('getBlob', { hash: blobHash })).bytes, blob.toString('base64'));
});

test('a receipt\'s transport authorities verify without its membership chain, and its member only with it', () => {
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'receipt-authorities');
  const files = inventory([blobHash, blob]);
  const intent = authorizeHostingTransfer({ source: cloudKey.publicKey, destination: desktop.publicKey, member: desktop.device,
    memberKey: desktop, moveId: uuid4(), membership: member, checkpoint, files });
  const offer = offerHostingTransfer(intent, cloudKey, member, { destination: desktop.publicKey });
  const receipt = acceptHostingTransfer(offer, desktop, member, { source: cloudKey.publicKey });
  const authorities = verifyHostingReceiptAuthorities(receipt);
  assert.deepEqual({ index: authorities.index, hash: authorities.hash }, { index: 1, hash: hostingTransferHash(receipt) });
  assert.ok(authorities.source.equals(cloudKey.publicKey) && authorities.destination.equals(desktop.publicKey));
  const refused = (value) => assert.throws(() => verifyHostingReceiptAuthorities(value), { code: 'BAD_HOSTING_TRANSFER' });
  refused({ ...receipt, payload: { ...receipt.payload, head: receipt.payload.head + 1 } });
  refused({ ...receipt, sourceSignature: receipt.destinationSignature });
  refused({ ...receipt, destinationSignature: receipt.sourceSignature });
  refused({ ...receipt, payload: { ...receipt.payload, destination: b64(phone1.publicKey) } });
  refused(offer);
  refused({ ...receipt, memberSignature: 1 });
  // The member's consent needs the chain: a receipt whose member did not sign passes here and only fails there.
  const unconsented = { ...receipt, memberSignature: receipt.sourceSignature };
  assert.equal(verifyHostingReceiptAuthorities(unconsented).index, 1);
  assert.throws(() => verifyHostingReceipt(unconsented, member, { source: cloudKey.publicKey, destination: desktop.publicKey }),
    { code: 'BAD_HOSTING_TRANSFER' });
});

test('a refusal covers one booking of one vault in one direction, signed by the authority that refuses it', () => {
  const moveId = uuid4();
  const booking = { vault: w.create.vault, moveId, direction: 'to-personal' };
  const refusal = refuseHostingTransfer(booking, cloudKey);
  assert.deepEqual(Object.keys(refusal).sort(), ['payload', 'signature']);
  assert.deepEqual(verifyHostingRefusal(refusal, { ...booking, authority: cloudKey.publicKey }),
    { v: 2, type: 'host.refusal', ...booking, authority: b64(cloudKey.publicKey) });
  const refused = (value, expected = { ...booking, authority: cloudKey.publicKey }) =>
    assert.throws(() => verifyHostingRefusal(value, expected), { code: 'BAD_HOSTING_TRANSFER' });
  // Another move, direction, vault or authority than the one the caller pinned.
  refused(refusal, { ...booking, moveId: uuid4(), authority: cloudKey.publicKey });
  refused(refusal, { ...booking, direction: 'to-cloud', authority: cloudKey.publicKey });
  refused(refusal, { ...booking, vault: 'A'.repeat(22), authority: cloudKey.publicKey });
  refused(refusal, { ...booking, authority: desktop.publicKey });
  refused(refusal, { ...booking, authority: undefined });
  // A payload changed after signing, or signed by a key other than the one it names.
  refused({ ...refusal, payload: { ...refusal.payload, moveId: uuid4() } }, { ...booking, moveId: refusal.payload.moveId, authority: cloudKey.publicKey });
  const forged = refuseHostingTransfer(booking, desktop);
  refused({ payload: { ...forged.payload, authority: b64(cloudKey.publicKey) }, signature: forged.signature });
  refused({ ...refusal, extra: 1 });
  refused({ payload: { ...refusal.payload, extra: 1 }, signature: refusal.signature });
  refused({ payload: { ...refusal.payload, type: 'host.transfer' }, signature: refusal.signature });
  assert.throws(() => refuseHostingTransfer({ ...booking, direction: 'sideways' }, cloudKey), { code: 'BAD_HOSTING_TRANSFER' });
});

test('a ready is the destination\'s signature over the exact intent, and the switch makes the same receipt the source used to accept', () => {
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'ready-and-switch');
  const files = inventory([blobHash, blob]);
  const intent = authorizeHostingTransfer({ source: cloudKey.publicKey, destination: desktop.publicKey, member: desktop.device,
    memberKey: desktop, moveId: uuid4(), membership: member, checkpoint, files });
  const ready = readyHostingTransfer(intent, desktop, member, { source: cloudKey.publicKey });
  assert.deepEqual(Object.keys(ready).sort(), ['destinationSignature', 'memberSignature', 'payload']);
  // Only the destination the intent names can sign it ready, and only the source it names can switch it.
  assert.throws(() => readyHostingTransfer(intent, phone1, member, { source: cloudKey.publicKey }), { code: 'BAD_HOSTING_TRANSFER' });
  const refused = (value, sourceKey = cloudKey) =>
    assert.throws(() => switchHostingTransfer(value, sourceKey, member, { destination: desktop.publicKey }), { code: 'BAD_HOSTING_TRANSFER' });
  refused(ready, desktop);
  refused({ ...ready, destinationSignature: ready.memberSignature });
  refused({ ...ready, payload: { ...ready.payload, head: ready.payload.head + 1 } });
  refused({ ...ready, sourceSignature: ready.destinationSignature });
  refused(intent);
  const receipt = switchHostingTransfer(ready, cloudKey, member, { destination: desktop.publicKey });
  // The format is unchanged: the receipt the switch makes is the one offer and accept made, signature for signature.
  const accepted = acceptHostingTransfer(offerHostingTransfer(intent, cloudKey, member, { destination: desktop.publicKey }),
    desktop, member, { source: cloudKey.publicKey });
  assert.deepEqual(Object.keys(receipt).sort(), Object.keys(accepted).sort());
  assert.deepEqual(receipt.payload, accepted.payload);
  assert.equal(receipt.memberSignature, accepted.memberSignature);
  assert.equal(verifyHostingReceipt(receipt, member, { source: cloudKey.publicKey, destination: desktop.publicKey }).index, 1);
  assert.equal(verifyHostingReceipt(accepted, member, { source: cloudKey.publicKey, destination: desktop.publicKey }).index, 1);
  assert.equal(verifyHostingReceiptAuthorities(receipt).index, 1);
});

// Two personal Hubs: the one holding the vault (desktop's transport key) and an empty one on a second computer.
function twoHubs(t) {
  const directory = mkdtempSync(join(tmpdir(), 'crescent-hosting-two-hubs-'));
  t.after(() => rmSync(directory, { recursive: true, force: true }));
  const second = key('second-computer');
  const open = (file) => (call) => {
    const hub = new SqliteHub(join(directory, file));
    try { return call(hub); } finally { hub.close(); }
  };
  const holder = open('holder.sqlite'), empty = open('empty.sqlite');
  const vault = w.create.vault;
  const from = (operation, input) => holder((hub) => hub.hostingTransfer(operation, input,
    { hubKey: desktop, peerKey: second.publicKey, device: desktop.device, vault }, now));
  const to = (operation, input) => empty((hub) => hub.hostingTransfer(operation, input,
    { hubKey: second, peerKey: desktop.publicKey, device: desktop.device, vault }, now));
  const { checkpoint } = initial({ local: holder, cloud: () => ({ applyVerifiedBillingUpdate() {} }) });
  const intentFor = (moveId = uuid4(), at = checkpoint) => authorizeHostingTransfer({ source: desktop.publicKey,
    destination: second.publicKey, member: desktop.device, memberKey: desktop, moveId, membership: member, checkpoint: at,
    files: inventory([blobHash, blob]) });
  return { holder, empty, from, to, second, vault, checkpoint, intentFor };
}

test('JS Hub, move home: a stop before the switch serves again on a signed refusal, the switch is refused, and the copy goes only on it', (t) => {
  const { holder, empty, from, to, second, vault, checkpoint, intentFor } = twoHubs(t);
  const intent = intentFor();
  const { moveId } = intent.payload;
  // The destination copies while the source serves, then the source pauses and the destination installs and signs ready.
  assert.deepEqual(to('receive', { moveId }), { ok: true });
  assert.equal(to('stage', { moveId, hash: blobHash, bytes: blob }).stored, true);
  assert.deepEqual(from('pause', { intent }), { ok: true, paused: true, deadline: now + PAUSE_MS });
  const queued = seal(w, 'phone1', 1, 1, commands().p[0]);
  assert.equal(holder((hub) => hub.append(queued, now)).error, 'MOVE_IN_PROGRESS');
  const { ready } = to('ready', { intent, membership: member, checkpoint });
  // Kept before the switch: the source signs the refusal of the whole booking and serves again.
  const { refusal } = from('resume', { moveId });
  verifyHostingRefusal(refusal, { vault, moveId, direction: 'to-personal', authority: desktop.publicKey });
  assert.deepEqual(from('resume', { moveId }), { ok: true, refusal });
  assert.equal(holder((hub) => hub.append(queued, now)).seq, 5);
  assert.deepEqual(from('switch', { ready }), { ok: false, error: 'MOVE_CANCELLED', refusal });
  assert.equal(from('pause', { intent }).error, 'MOVE_CANCELLED');
  // The installed copy is deleted only on the source's refusal of this booking.
  assert.equal(to('discard', { moveId }).error, 'BAD_HOSTING_TRANSFER');
  assert.equal(to('discard', { moveId, refusal: refuseHostingTransfer({ vault, moveId, direction: 'to-personal' }, second) }).error,
    'BAD_HOSTING_TRANSFER');
  assert.equal(to('discard', { moveId, refusal: refuseHostingTransfer({ vault, moveId, direction: 'to-cloud' }, desktop) }).error,
    'BAD_HOSTING_TRANSFER');
  assert.equal(empty((hub) => hub.bootstrap(desktop.device, now)).head, 4);
  assert.deepEqual(to('discard', { moveId, refusal }), { ok: true });
  assert.deepEqual(to('discard', { moveId, refusal }), { ok: true });
  assert.notEqual(empty((hub) => hub.bootstrap(desktop.device, now)).head, 4);
  assert.equal(to('receive', { moveId }).error, 'MOVE_CANCELLED');

  // The next attempt switches before any stop: a stop after it answers the receipt, never a refusal.
  const next = snapshotOf(w, 'desktop', 5, 1, 3, { [desktop.device]: 1, [phone1.device]: 1 }, [
    { command: commands().d[0], device: desktop.device, seq: 4 }, { command: commands().p[0], device: phone1.device, seq: 5 },
  ], 'two-hubs-next');
  assert.equal(holder((hub) => hub.putSnapshot(next, now)).stored, true);
  const again = intentFor(uuid4(), next);
  assert.deepEqual(to('receive', { moveId: again.payload.moveId }), { ok: true });
  assert.equal(to('stage', { moveId: again.payload.moveId, hash: blobHash, bytes: blob }).stored, true);
  assert.deepEqual(from('pause', { intent: again }), { ok: true, paused: true, deadline: now + PAUSE_MS });
  const { ready: readyAgain } = to('ready', { intent: again, membership: member, checkpoint: next });
  const { receipt } = from('switch', { ready: readyAgain });
  assert.deepEqual(from('switch', { ready: readyAgain }), { ok: true, receipt });
  assert.deepEqual(from('resume', { moveId: again.payload.moveId }), { ok: true, receipt });
  assert.equal(holder((hub) => hub.append(seal(w, 'phone1', 1, 2, commands().p[1]), now)).error, 'HUB_MOVED');
  assert.equal(to('open', { receipt }).ok, true);
  assert.equal(empty((hub) => hub.append(seal(w, 'phone1', 1, 2, commands().p[1]), now)).seq, 6);
});

test('JS Hub, upload: the destination refuses the whole booking, the source resumes on that refusal alone, and an activation first wins', (t) => {
  const { holder, from, to, second, vault, checkpoint, intentFor } = twoHubs(t);
  const intent = intentFor();
  const { moveId } = intent.payload;
  // Here the holder uploads to the empty Hub: it freezes and offers, the empty Hub stages the copy.
  const upFrom = (operation, input) => holder((hub) => hub.hostingTransfer(operation, input,
    { hubKey: desktop, peerKey: second.publicKey, device: desktop.device, vault }, now));
  const { offer } = upFrom('freeze', { intent });
  assert.equal(to('prepare', { offer, membership: member, checkpoint }).staged, true);
  const queued = seal(w, 'phone1', 1, 1, commands().p[0]);
  assert.equal(holder((hub) => hub.append(queued, now)).error, 'MOVE_IN_PROGRESS');
  const { refusal } = to('refuse', { moveId });
  verifyHostingRefusal(refusal, { vault, moveId, direction: 'to-cloud', authority: second.publicKey });
  assert.deepEqual(to('refuse', { moveId }), { ok: true, refusal });
  assert.equal(to('activate', { moveId }).ok, false);
  assert.equal(to('prepare', { offer, membership: member, checkpoint }).error, 'MOVE_CANCELLED');
  // The source resumes on the refusal its pinned destination signed, for this move and direction only.
  assert.equal(upFrom('abort', { refusal: refuseHostingTransfer({ vault, moveId, direction: 'to-cloud' }, phone1) }).error,
    'BAD_HOSTING_TRANSFER');
  assert.equal(upFrom('abort', { refusal: refuseHostingTransfer({ vault, moveId, direction: 'to-personal' }, second) }).error,
    'BAD_HOSTING_TRANSFER');
  assert.equal(holder((hub) => hub.append(queued, now)).error, 'MOVE_IN_PROGRESS');
  assert.equal(upFrom('abort', { refusal }).ok, true);
  assert.equal(upFrom('abort', { refusal }).ok, true);
  assert.equal(holder((hub) => hub.append(queued, now)).seq, 5);
  assert.equal(upFrom('freeze', { intent }).error, 'MOVE_CANCELLED');

  // The next upload activates first: the destination's refusal then answers the receipt.
  const next = snapshotOf(w, 'desktop', 5, 1, 3, { [desktop.device]: 1, [phone1.device]: 1 }, [
    { command: commands().d[0], device: desktop.device, seq: 4 }, { command: commands().p[0], device: phone1.device, seq: 5 },
  ], 'two-hubs-upload-next');
  assert.equal(holder((hub) => hub.putSnapshot(next, now)).stored, true);
  const again = intentFor(uuid4(), next);
  const { offer: offerAgain } = upFrom('freeze', { intent: again });
  assert.equal(to('prepare', { offer: offerAgain, membership: member, checkpoint: next }).staged, true);
  assert.equal(to('stage', { moveId: again.payload.moveId, hash: blobHash, bytes: blob }).stored, true);
  const { receipt } = to('activate', { moveId: again.payload.moveId });
  assert.deepEqual(to('refuse', { moveId: again.payload.moveId }), { ok: true, receipt });
  assert.equal(upFrom('complete', { receipt }).ok, true);
});

// Several SQLite Hubs, each with its own transport key: personal ones (computers) and hosted ones (Crescent Cloud's side
// of every transfer, hostedService). Every call reopens the Hub's file, so each step also survives a restart.
function hostingHubs(t) {
  const directory = mkdtempSync(join(tmpdir(), 'crescent-hosting-hubs-'));
  t.after(() => rmSync(directory, { recursive: true, force: true }));
  const vault = w.create.vault;
  const hubAt = (name, { hostedService = false } = {}) => {
    const path = join(directory, name + '.sqlite');
    const open = (call) => {
      const hub = new SqliteHub(path, { hostedService });
      try { return call(hub); } finally { hub.close(); }
    };
    return { name, path, key: key('transport-' + name), open };
  };
  // One transfer step at one Hub, pinning the other side's transport key.
  const step = (at, peer, operation, input, context = {}) => at.open((hub) => hub.hostingTransfer(operation, input,
    { hubKey: at.key, peerKey: peer.key.publicKey, device: desktop.device, vault, ...context }, now));
  const position = (receipt) => receipt ? { index: receipt.payload.index, hash: hostingTransferHash(receipt) } : undefined;
  const intentFor = (source, destination, checkpoint, previous) => authorizeHostingTransfer({
    source: source.key.publicKey, destination: destination.key.publicKey, member: desktop.device, memberKey: desktop,
    moveId: uuid4(), previous: position(previous), membership: member, checkpoint, files: inventory([blobHash, blob]) });
  // An upload: the source freezes, the destination stages and signs last; the source stores the receipt unless its reply
  // is lost (complete: false).
  const upload = (source, destination, checkpoint, previous, { complete = true } = {}) => {
    const intent = intentFor(source, destination, checkpoint, previous);
    const { moveId } = intent.payload;
    const { offer } = step(source, destination, 'freeze', { intent });
    assert.equal(step(destination, source, 'prepare', { offer, membership: member, checkpoint },
      { previous: position(previous) }).staged, true);
    assert.equal(step(destination, source, 'stage', { moveId, hash: blobHash, bytes: blob }).stored, true);
    const { receipt } = step(destination, source, 'activate', { moveId });
    if (complete) assert.equal(step(source, destination, 'complete', { receipt }).ok, true);
    return receipt;
  };
  // A move home: the destination copies, the source pauses, the destination signs ready, the source switches, and the
  // destination opens. `receipts`: what a former Hub follows first.
  const moveHome = (source, destination, checkpoint, previous, { receipts } = {}) => {
    const intent = intentFor(source, destination, checkpoint, previous);
    const { moveId } = intent.payload;
    assert.deepEqual(step(destination, source, 'receive', { moveId, ...(receipts && { receipts, membership: member }) },
      { previous: position(previous) }), { ok: true });
    assert.equal(step(destination, source, 'stage', { moveId, hash: blobHash, bytes: blob }).stored, true);
    assert.equal(step(source, destination, 'pause', { intent }).paused, true);
    const { ready } = step(destination, source, 'ready', { intent, membership: member, checkpoint });
    const { receipt } = step(source, destination, 'switch', { ready });
    assert.equal(step(destination, source, 'open', { receipt }).ok, true);
    return receipt;
  };
  return { vault, hubAt, step, position, intentFor, upload, moveHome };
}

const holding = (hub) => initial({ local: hub.open, cloud: () => ({ applyVerifiedBillingUpdate() {} }) }).checkpoint;

test('JS Hub: a late refusal of a committed move answers its receipt, after a later move and a restart (finding 8)', (t) => {
  const { hubAt, step, upload, moveHome } = hostingHubs(t);
  const a = hubAt('computer-a'), b = hubAt('computer-b'), cloud = hubAt('cloud', { hostedService: true });
  const checkpoint = holding(a);
  // A uploads; Cloud activates, and A loses the reply. Cloud then moves the vault home to B.
  const uploaded = upload(a, cloud, checkpoint, null, { complete: false });
  const home = moveHome(cloud, b, checkpoint, uploaded);
  // The authority state now holds B's receipt; each move id still ends once.
  assert.deepEqual(step(cloud, a, 'refuse', { moveId: uploaded.payload.moveId }), { ok: true, receipt: uploaded });
  assert.deepEqual(step(cloud, a, 'activate', { moveId: uploaded.payload.moveId }), { ok: true, receipt: uploaded });
  assert.deepEqual(step(cloud, b, 'resume', { moveId: home.payload.moveId }), { ok: true, receipt: home });
  // The other order, across a second move: B uploads back, then the late stops arrive.
  const back = upload(b, cloud, checkpoint, home);
  assert.deepEqual(step(cloud, a, 'refuse', { moveId: uploaded.payload.moveId }), { ok: true, receipt: uploaded });
  assert.deepEqual(step(cloud, b, 'resume', { moveId: home.payload.moveId }), { ok: true, receipt: home });
  assert.deepEqual(step(cloud, b, 'refuse', { moveId: back.payload.moveId }), { ok: true, receipt: back });
  // A never resumes writing on a refusal: it completes with its receipt and stays moved.
  assert.equal(step(a, cloud, 'complete', { receipt: uploaded }).ok, true);
  assert.equal(a.open((hub) => hub.append(seal(w, 'phone1', 1, 1, commands().p[0]), now)).error, 'HUB_MOVED');
});

test('JS Hub: a former Hub follows the receipts made since its own and takes the vault back: A, Cloud 1, B, Cloud 2, A (finding 9)', (t) => {
  const { hubAt, step, position, intentFor, upload, moveHome } = hostingHubs(t);
  const a = hubAt('computer-a'), b = hubAt('computer-b');
  const cloud1 = hubAt('cloud-generation-1', { hostedService: true }), cloud2 = hubAt('cloud-generation-2', { hostedService: true });
  const checkpoint = holding(a);
  const first = upload(a, cloud1, checkpoint, null);
  const second = moveHome(cloud1, b, checkpoint, first);
  // B writes while it holds the vault, then uploads to the next generation.
  assert.equal(b.open((hub) => hub.append(seal(w, 'phone1', 1, 1, commands().p[0]), now)).seq, 5);
  const next = snapshotOf(w, 'desktop', 5, 1, 3, { [desktop.device]: 1, [phone1.device]: 1 }, [
    { command: commands().d[0], device: desktop.device, seq: 4 }, { command: commands().p[0], device: phone1.device, seq: 5 },
  ], 'former-hub-next');
  assert.equal(b.open((hub) => hub.putSnapshot(next, now)).stored, true);
  const third = upload(b, cloud2, next, second);

  // A, on its existing database, still holds the receipt that took the vault to generation 1.
  const intent = intentFor(cloud2, a, next, third);
  const { moveId } = intent.payload;
  assert.equal(step(a, cloud2, 'receive', { moveId }).error, 'UNAUTHORIZED');
  // The receipts are verified link by link from A's own position, against its chain and head.
  assert.equal(step(a, cloud2, 'receive', { moveId, receipts: [third], membership: member }).error, 'BAD_HOSTING_TRANSFER');
  assert.equal(step(a, cloud2, 'receive', { moveId, receipts: [second], membership: member }).error, 'UNAUTHORIZED');
  assert.equal(step(a, cloud2, 'receive', { moveId, receipts: [second, third], membership: [w.create, w.addRecovery] }).error,
    'BAD_HOSTING_TRANSFER');
  assert.equal(step(a, cloud2, 'receive', { moveId, receipts: [{ ...second, sourceSignature: second.memberSignature }, third],
    membership: member }).error, 'BAD_HOSTING_TRANSFER');
  assert.equal(a.open((hub) => hub.hostingTransfer('status', {}, { device: desktop.device }, now)).state.receipt.payload.moveId,
    first.payload.moveId);
  assert.deepEqual(step(a, cloud2, 'receive', { moveId, receipts: [second, third], membership: member }), { ok: true });
  // Kept: after a restart the retry is the same move, and the followed receipt is the position A continues.
  assert.deepEqual(step(a, cloud2, 'receive', { moveId }), { ok: true });
  const pending = a.open((hub) => hub.hostingTransfer('status', {}, { device: desktop.device }, now)).state;
  assert.deepEqual(pending.previous, position(third));
  assert.deepEqual(pending.before.receipt, third);
  assert.equal(step(a, cloud2, 'stage', { moveId, hash: blobHash, bytes: blob }).stored, true);
  assert.equal(step(cloud2, a, 'pause', { intent }).paused, true);
  const { ready } = step(a, cloud2, 'ready', { intent, membership: member, checkpoint: next });
  const { receipt } = step(cloud2, a, 'switch', { ready });
  assert.equal(step(a, cloud2, 'open', { receipt }).ok, true);
  assert.equal(verifyHostingReceipt(receipt, member, { source: cloud2.key.publicKey, destination: a.key.publicKey,
    previous: position(third) }).index, 4);
  assert.deepEqual(a.open((hub) => hub.bootstrap(recovery.device, now)).snapshot, next);
  assert.equal(a.open((hub) => hub.append(seal(w, 'phone1', 1, 2, commands().p[1]), now)).seq, 6);
});

test('JS Hub: a former Hub keeps the receipts it followed when it drops the copy it was receiving', (t) => {
  const { hubAt, step, intentFor, upload, moveHome } = hostingHubs(t);
  const a = hubAt('computer-a'), b = hubAt('computer-b');
  const cloud1 = hubAt('cloud-generation-1', { hostedService: true }), cloud2 = hubAt('cloud-generation-2', { hostedService: true });
  const checkpoint = holding(a);
  const first = upload(a, cloud1, checkpoint, null);
  const second = moveHome(cloud1, b, checkpoint, first);
  const third = upload(b, cloud2, checkpoint, second);
  const intent = intentFor(cloud2, a, checkpoint, third);
  const { moveId } = intent.payload;
  assert.deepEqual(step(a, cloud2, 'receive', { moveId, receipts: [second, third], membership: member }), { ok: true });
  assert.equal(step(a, cloud2, 'discard', { moveId }).ok, true);
  const state = a.open((hub) => hub.hostingTransfer('status', {}, { device: desktop.device }, now)).state;
  assert.equal(state.phase, 'moved');
  assert.deepEqual(state.receipt, third);
  // The next attempt receives from the current Cloud pin without following again.
  const again = intentFor(cloud2, a, checkpoint, third);
  assert.deepEqual(step(a, cloud2, 'receive', { moveId: again.payload.moveId }), { ok: true });
});

test('JS Hub: a restart during the copy of a move home still shows the pending move to its member (finding 10)', (t) => {
  const { hubAt, step, intentFor } = hostingHubs(t);
  const a = hubAt('computer-a'), b = hubAt('computer-b');
  const checkpoint = holding(a);
  const intent = intentFor(a, b, checkpoint, null);
  const { moveId } = intent.payload;
  assert.deepEqual(step(b, a, 'receive', { moveId }), { ok: true });
  assert.equal(step(b, a, 'stage', { moveId, hash: blobHash, bytes: blob }).stored, true);
  // B reopens its file with no chain installed yet: status still names the move it is receiving.
  const status = b.open((hub) => hub.hostingTransfer('status', {}, { device: desktop.device }, now));
  assert.equal(status.ok, true);
  assert.equal(status.state.phase, 'receiving');
  assert.equal(status.state.moveId, moveId);
  assert.equal(status.head, 0);
  // Only to that member: anyone else learns nothing.
  assert.equal(b.open((hub) => hub.hostingTransfer('status', {}, { device: phone1.device }, now)).error, 'NOT_FOUND');
  assert.equal(step(a, b, 'pause', { intent }).paused, true);
  const { ready } = step(b, a, 'ready', { intent, membership: member, checkpoint });
  assert.deepEqual(b.open((hub) => hub.hostingTransfer('status', {}, { device: desktop.device }, now)).state.ready, ready);
});

test('JS Hub: a personal Hub refuses a direct handover once the vault has hosted history, also for a move prepared before (finding 7)', (t) => {
  const { hubAt, step, intentFor, upload, moveHome, vault } = hostingHubs(t);
  const a = hubAt('computer-a'), b = hubAt('computer-b'), cloud = hubAt('cloud', { hostedService: true });
  const checkpoint = holding(a);
  // Before any hosted history, B prepares to take the vault directly from A.
  const direct = intentFor(a, b, checkpoint, null);
  assert.deepEqual(step(b, a, 'receive', { moveId: direct.payload.moveId }), { ok: true });
  // The vault then goes to Crescent Cloud and comes home to A.
  const uploaded = upload(a, cloud, checkpoint, null);
  const home = moveHome(cloud, a, checkpoint, uploaded);
  const hosted = { ok: false, error: 'NOT_READY', reason: 'hosted' };
  // A new direct move continuing the chain: A, on Cloud's side of it, refuses to pause.
  const again = intentFor(a, b, checkpoint, home);
  assert.deepEqual(step(a, b, 'pause', { intent: again }), hosted);
  // The prepared move resumed: refused the same way, before anything else is checked.
  assert.deepEqual(step(a, b, 'pause', { intent: direct }), hosted);
  // B on Cloud's side of an upload: refused at preflight and prepare, since the offer continues a hosted chain.
  const up = intentFor(a, b, checkpoint, home);
  const { offer } = step(a, b, 'freeze', { intent: up });
  assert.deepEqual(step(b, a, 'preflight', { intent: up, membership: member, checkpoint }), hosted);
  assert.deepEqual(step(b, a, 'prepare', { offer, membership: member, checkpoint }), hosted);
  // A resumes on B's refusal and serves again.
  const { refusal } = step(b, a, 'refuse', { moveId: up.payload.moveId });
  assert.equal(step(a, b, 'abort', { refusal }).ok, true);
  assert.equal(a.open((hub) => hub.append(seal(w, 'phone1', 1, 1, commands().p[0]), now)).seq, 5);
  // Hosted history is kept with the vault itself, and Crescent Cloud's side is never refused for it.
  const db = new DatabaseSync(a.path);
  try {
    assert.equal(db.prepare("SELECT value FROM hub_meta WHERE key = 'hosted_history'").get()?.value, '1');
  } finally { db.close(); }
  assert.equal(step(cloud, a, 'resume', { moveId: home.payload.moveId }).receipt.payload.moveId, home.payload.moveId);
  assert.equal(vault, w.create.vault);
});

test('Node Cloud: an exact retry of a committed activation answers its receipt after the plan lapsed (finding 11)', async (t) => {
  const setupResult = setup(t);
  const { cloud, hostedTransfer, localTransfer } = setupResult;
  const { checkpoint } = initial(setupResult);
  const intent = authorizeHostingTransfer({
    source: desktop.publicKey, destination: cloudKey.publicKey, member: desktop.device, memberKey: desktop,
    moveId: uuid4(), membership: member, checkpoint, files: inventory([blobHash, blob]),
  });
  const { moveId } = intent.payload;
  const { offer } = localTransfer('freeze', { intent });
  assert.equal((await hostedTransfer('prepare', { offer, membership: member, checkpoint })).staged, true);
  assert.equal((await hostedTransfer('stage', { moveId, hash: blobHash, bytes: blob })).stored, true);
  const { receipt } = await hostedTransfer('activate', { moveId });
  // The reply is lost, then the plan lapses before the computer retries.
  cloud().applyVerifiedBillingUpdate(accountId, { ...entitlement, revision: 2, state: 'lapsed' });
  assert.deepEqual(await hostedTransfer('activate', { moveId }), { ok: true, receipt });
  assert.deepEqual(await hostedTransfer('prepare', { offer, membership: member, checkpoint }), { ok: true, receipt });
  assert.deepEqual(await hostedTransfer('preflight', { intent, membership: member, checkpoint }), { ok: true, ready: true });
  assert.equal(localTransfer('complete', { receipt }).ok, true);
});

test('Node Cloud: preflight, the accounts service stop, the pause deadline, and the lapsed export of a booked move home (finding 18)', async (t) => {
  let time = now;
  const setupResult = setup(t, { clock: () => time });
  const { cloud, hosted, hostedTransfer, localTransfer } = setupResult;
  const { checkpoint } = initial(setupResult);
  const vault = w.create.vault;
  // A real preflight: checked before the computer freezes, and refused for new work while the plan is lapsed.
  const intent = authorizeHostingTransfer({
    source: desktop.publicKey, destination: cloudKey.publicKey, member: desktop.device, memberKey: desktop,
    moveId: uuid4(), membership: member, checkpoint, files: inventory([blobHash, blob]),
  });
  const changed = snapshotOf(w, 'desktop', 4, 1, 3, {}, [], 'preflight-changed');
  assert.equal((await hostedTransfer('preflight', { intent, membership: member, checkpoint: changed })).error, 'BAD_HOSTING_TRANSFER');
  cloud().applyVerifiedBillingUpdate(accountId, { ...entitlement, revision: 2, state: 'lapsed' });
  assert.equal((await hostedTransfer('preflight', { intent, membership: member, checkpoint })).error, 'ENTITLEMENT_INACTIVE');
  cloud().applyVerifiedBillingUpdate(accountId, { ...entitlement, revision: 3, paidThrough: now + 10 * PAUSE_MS });
  assert.deepEqual(await hostedTransfer('preflight', { intent, membership: member, checkpoint }), { ok: true, ready: true });
  const { offer } = localTransfer('freeze', { intent });
  assert.equal((await hostedTransfer('prepare', { offer, membership: member, checkpoint })).staged, true);
  assert.equal((await hostedTransfer('stage', { moveId: intent.payload.moveId, hash: blobHash, bytes: blob })).stored, true);
  const { receipt } = await hostedTransfer('activate', { moveId: intent.payload.moveId });
  assert.equal(localTransfer('complete', { receipt }).ok, true);
  // Stopping after the activation answers the receipt: the first terminal step wins.
  assert.deepEqual(await cloud().stop(accountId, { vault, moveId: intent.payload.moveId, direction: 'to-cloud' }),
    { ok: true, outcome: { moveId: intent.payload.moveId, direction: 'to-cloud', result: 'committed', receipt } });

  // While lapsed, the member of a booked move home may seal its export checkpoint at the current head; nothing else.
  const homeAt = (snapshot) => authorizeHostingTransfer({
    source: cloudKey.publicKey, destination: desktop.publicKey, member: desktop.device, memberKey: desktop,
    moveId: uuid4(), previous: { index: 1, hash: hostingTransferHash(receipt) }, membership: member, checkpoint: snapshot,
    files: inventory([blobHash, blob]) });
  assert.equal((await hosted('append', { envelope: seal(w, 'phone1', 1, 1, commands().p[0]) }, phone1)).seq, 5);
  cloud().applyVerifiedBillingUpdate(accountId, { ...entitlement, revision: 4, state: 'lapsed' });
  const exported = snapshotOf(w, 'desktop', 5, 1, 3, { [desktop.device]: 1, [phone1.device]: 1 }, [
    { command: commands().d[0], device: desktop.device, seq: 4 }, { command: commands().p[0], device: phone1.device, seq: 5 },
  ], 'lapsed-export');
  assert.equal((await hosted('putSnapshot', { snapshot: exported })).error, 'ENTITLEMENT_INACTIVE');
  const kept = homeAt(exported);
  const booking = { vault, moveId: kept.payload.moveId, direction: 'to-personal', member: desktop.device,
    destination: b64(desktop.publicKey) };
  assert.equal(cloud().prepareTransfer(accountId, { ...booking, vault: 'A'.repeat(22) }).error, 'NOT_FOUND');
  assert.equal(cloud().prepareTransfer(accountId, { ...booking, member: recovery.device }).error, 'UNAUTHORIZED');
  assert.equal(cloud().prepareTransfer(accountId, booking).ok, true);
  assert.equal(cloud().prepareTransfer(accountId, booking).ok, true);
  assert.equal(cloud().prepareTransfer(accountId, { ...booking, moveId: uuid4() }).error, 'MOVE_IN_PROGRESS');
  assert.equal((await hosted('putSnapshot', { snapshot: exported }, phone1)).error, 'ENTITLEMENT_INACTIVE');
  const stale = snapshotOf(w, 'desktop', 4, 1, 3, { [desktop.device]: 1 },
    [{ command: commands().d[0], device: desktop.device, seq: 4 }], 'lapsed-export-stale');
  assert.equal((await hosted('putSnapshot', { snapshot: stale })).error, 'ENTITLEMENT_INACTIVE');
  assert.equal((await hosted('putSnapshot', { snapshot: exported })).stored, true);
  assert.equal((await hosted('putBlob', { hash: extraHash, bytes: extra.toString('base64') })).error, 'ENTITLEMENT_INACTIVE');

  // The member keeps the vault here: the accounts service stops the paused move home, and Cloud serves again.
  assert.deepEqual(await hostedTransfer('pause', { intent: kept }), { ok: true, paused: true, deadline: time + PAUSE_MS });
  assert.equal((await hostedTransfer('resume', { moveId: kept.payload.moveId })).error, 'BAD_REQUEST');
  assert.equal((await hostedTransfer('refuse', { moveId: kept.payload.moveId })).error, 'BAD_REQUEST');
  const stopped = await cloud().stop(accountId, booking);
  assert.equal(stopped.outcome.result, 'refused');
  verifyHostingRefusal(stopped.outcome.refusal, { vault, moveId: kept.payload.moveId, direction: 'to-personal',
    authority: cloudKey.publicKey });
  assert.deepEqual(await cloud().stop(accountId, booking), stopped);
  assert.equal((await hostedTransfer('status', {})).state.phase, 'active');
  assert.equal((await hostedTransfer('pause', { intent: kept })).error, 'MOVE_CANCELLED');
  assert.equal(cloud().prepareTransfer(accountId, booking).error, 'MOVE_CANCELLED');

  // A pause that outlives its deadline closes by itself, with the same signed refusal, and Cloud serves again.
  const late = homeAt(exported);
  const lateBooking = { ...booking, moveId: late.payload.moveId };
  assert.equal(cloud().prepareTransfer(accountId, lateBooking).ok, true);
  const { deadline } = await hostedTransfer('pause', { intent: late });
  assert.equal(deadline, time + PAUSE_MS);
  time = deadline;
  assert.deepEqual(await cloud().expirePause(accountId), { ok: true, closed: false });
  assert.deepEqual(await hostedTransfer('pause', { intent: late }), { ok: true, paused: true, deadline });
  time = deadline + 1;
  // The repeated pause after the deadline: the refusal is committed first and the answer is MOVE_CANCELLED.
  assert.equal((await hostedTransfer('pause', { intent: late })).error, 'MOVE_CANCELLED');
  assert.equal((await hostedTransfer('status', {})).state.phase, 'active');
  const expired = await cloud().stop(accountId, lateBooking);
  assert.equal(expired.outcome.result, 'refused');
  assert.equal((await hostedTransfer('switch', { ready: readyHostingTransfer(late, desktop, member,
    { source: cloudKey.publicKey, previous: { index: 1, hash: hostingTransferHash(receipt) } }) })).refusal.signature,
  expired.outcome.refusal.signature);
  assert.deepEqual(await cloud().expirePause(accountId), { ok: true, closed: false });

  // And the housekeeping call closes an overdue pause without any request.
  const idle = homeAt(exported);
  assert.equal(cloud().prepareTransfer(accountId, { ...booking, moveId: idle.payload.moveId }).ok, true);
  assert.equal((await hostedTransfer('pause', { intent: idle })).paused, true);
  time += PAUSE_MS + 1;
  assert.deepEqual(await cloud().expirePause(accountId), { ok: true, closed: true });
  assert.equal((await hostedTransfer('status', {})).state.phase, 'active');
});

test('Node Cloud: while lapsed, the booked member may add a missing Recovery Kit and nothing else (finding 18)', async (t) => {
  const { cloud, hosted } = setup(t);
  const vault = w.create.vault;
  cloud().applyVerifiedBillingUpdate(accountId, entitlement);
  assert.equal((await hosted('createVault', { record: w.create })).ok, true);
  assert.equal((await hosted('appendMember', { record: w.addRecovery })).ok, true);
  assert.equal((await hosted('appendMember', { record: w.addPhone1 })).ok, true);
  // The Recovery Kit is revoked, so no transfer can start (each needs an active Kit), and then the plan lapses.
  const revokeKit = revokeRecord({ vault, prev: w.addPhone1, index: 4, newEpoch: 2, signerKey: desktop, device: recovery.device,
    remaining: [desktop, phone1].map((x) => ({ device: x.device, publicKey: x.publicKey, ephemeral: w.eph('kit-gone-' + x.device) })),
    newVaultKey: w.K[2] });
  assert.equal((await hosted('appendMember', { record: revokeKit })).ok, true);
  cloud().applyVerifiedBillingUpdate(accountId, { ...entitlement, revision: 2, state: 'lapsed' });
  const kitBy = (signerKey, publicKey = w.k.stranger.publicKey, role = 'recovery', prev = revokeKit, index = 5) => addRecord({
    vault, prev, index, epoch: 2, signerKey, publicKey, role, vaultKey: w.K[2], ephemeral: w.eph('repair-' + index + role) });
  const kit = kitBy(desktop);
  assert.equal((await hosted('appendMember', { record: kit })).error, 'ENTITLEMENT_INACTIVE');
  assert.equal(cloud().prepareTransfer(accountId, { vault, moveId: uuid4(), direction: 'to-personal', member: desktop.device,
    destination: b64(desktop.publicKey) }).ok, true);
  // Not an ordinary seat, and not by a member other than the booked one.
  assert.equal((await hosted('appendMember', { record: kitBy(desktop, w.k.phone2.publicKey, 'member') })).error, 'ENTITLEMENT_INACTIVE');
  assert.equal((await hosted('appendMember', { record: kitBy(phone1) }, phone1)).error, 'ENTITLEMENT_INACTIVE');
  // The new epoch needs its checkpoint first: the booked member's export checkpoint at the current head.
  assert.equal((await hosted('appendMember', { record: kit })).error, 'SNAPSHOT_REQUIRED');
  assert.equal((await hosted('putSnapshot', { snapshot: snapshotOf(w, 'desktop', 4, 2, 4, {}, [], 'kit-repair') })).stored, true);
  assert.equal((await hosted('appendMember', { record: kit })).ok, true);
  // Once the vault has a Kit, no second one.
  assert.equal((await hosted('appendMember', { record: kitBy(desktop, w.k.phone2.publicKey, 'recovery', kit, 6) })).error,
    'ENTITLEMENT_INACTIVE');
});

// The re-review of step 1 (review-notes/astra-rereview-step1-pr370.md, N1 to N4).

// An upload from the computer to the Node Cloud, activated and completed: the receipt a move home continues.
async function uploaded({ hostedTransfer, localTransfer }, checkpoint) {
  const intent = authorizeHostingTransfer({
    source: desktop.publicKey, destination: cloudKey.publicKey, member: desktop.device, memberKey: desktop,
    moveId: uuid4(), membership: member, checkpoint, files: inventory([blobHash, blob]),
  });
  const { moveId } = intent.payload;
  const { offer } = localTransfer('freeze', { intent });
  assert.equal((await hostedTransfer('prepare', { offer, membership: member, checkpoint })).staged, true);
  assert.equal((await hostedTransfer('stage', { moveId, hash: blobHash, bytes: blob })).stored, true);
  return { intent, offer };
}
const homeFrom = (receipt, checkpoint) => authorizeHostingTransfer({
  source: cloudKey.publicKey, destination: desktop.publicKey, member: desktop.device, memberKey: desktop, moveId: uuid4(),
  previous: { index: 1, hash: hostingTransferHash(receipt) }, membership: member, checkpoint, files: inventory([blobHash, blob]) });
const bookingOf = (intent) => ({ vault: w.create.vault, moveId: intent.payload.moveId, direction: 'to-personal',
  member: desktop.device, destination: b64(desktop.publicKey) });

test('Node Cloud: a stop naming the other direction changes nothing, and the right stop or the deadline still closes the move (re-review N1)', async (t) => {
  let time = now;
  const setupResult = setup(t, { clock: () => time });
  const { cloud, hosted, hostedTransfer, localTransfer } = setupResult;
  const { checkpoint } = initial(setupResult);
  const vault = w.create.vault;
  cloud().applyVerifiedBillingUpdate(accountId, { ...entitlement, revision: 2, paidThrough: now + 100 * PAUSE_MS });
  const stop = (moveId, direction) => cloud().stop(accountId, { vault, moveId, direction });
  const notFound = { ok: false, error: 'NOT_FOUND' };

  // An upload staged at Cloud: a stop naming it as a move home neither fences it nor signs anything.
  const { intent } = await uploaded(setupResult, checkpoint);
  const upload = intent.payload.moveId;
  assert.deepEqual(await stop(upload, 'to-personal'), notFound);
  assert.equal((await hostedTransfer('status', {})).state.phase, 'staged');
  const { receipt } = await hostedTransfer('activate', { moveId: upload });
  assert.equal(receipt.payload.moveId, upload);
  // Its committed outcome is answered in its own direction only, never labelled with the caller's.
  assert.deepEqual(await stop(upload, 'to-personal'), notFound);
  assert.deepEqual(await stop(upload, 'to-cloud'),
    { ok: true, outcome: { moveId: upload, direction: 'to-cloud', result: 'committed', receipt } });
  assert.equal(localTransfer('complete', { receipt }).ok, true);

  // A paused move home: a stop naming it as an upload changes nothing, and the pause still ends at its deadline.
  const late = homeFrom(receipt, checkpoint);
  assert.equal(cloud().prepareTransfer(accountId, bookingOf(late)).ok, true);
  const { deadline } = await hostedTransfer('pause', { intent: late });
  assert.deepEqual(await stop(late.payload.moveId, 'to-cloud'), notFound);
  assert.equal((await hostedTransfer('status', {})).state.phase, 'paused');
  time = deadline + 1;
  assert.deepEqual(await cloud().expirePause(accountId), { ok: true, closed: true });
  assert.equal((await hostedTransfer('status', {})).state.phase, 'active');
  const expired = await stop(late.payload.moveId, 'to-personal');
  assert.equal(expired.outcome.result, 'refused');
  verifyHostingRefusal(expired.outcome.refusal, { vault, moveId: late.payload.moveId, direction: 'to-personal',
    authority: cloudKey.publicKey });
  assert.deepEqual(await stop(late.payload.moveId, 'to-cloud'), notFound);
  assert.deepEqual(await cloud().expirePause(accountId), { ok: true, closed: false });

  // Another paused move home: the wrong stop, then the right one, and Cloud takes a write and a new booking.
  const kept = homeFrom(receipt, checkpoint);
  assert.equal(cloud().prepareTransfer(accountId, bookingOf(kept)).ok, true);
  assert.equal((await hostedTransfer('pause', { intent: kept })).paused, true);
  assert.deepEqual(await stop(kept.payload.moveId, 'to-cloud'), notFound);
  assert.equal(cloud().prepareTransfer(accountId, bookingOf(kept)).ok, true);
  const stopped = await stop(kept.payload.moveId, 'to-personal');
  assert.equal(stopped.outcome.result, 'refused');
  verifyHostingRefusal(stopped.outcome.refusal, { vault, moveId: kept.payload.moveId, direction: 'to-personal',
    authority: cloudKey.publicKey });
  assert.deepEqual(await stop(kept.payload.moveId, 'to-personal'), stopped);
  assert.equal((await hostedTransfer('status', {})).state.phase, 'active');
  assert.equal((await hosted('append', { envelope: seal(w, 'phone1', 1, 1, commands().p[0]) }, phone1)).seq, 5);
  assert.equal(cloud().prepareTransfer(accountId, bookingOf(homeFrom(receipt, checkpoint))).ok, true);
});

test('Node Cloud: one decision time under the account lock, and an expiry commits even when its call is refused (re-review N2)', async (t) => {
  let time = now;
  let ticking = false;
  // While ticking, every read of the clock is a millisecond later than the last.
  const setupResult = setup(t, { clock: () => ticking ? time++ : time });
  const { cloud, hosted, hostedTransfer, localTransfer } = setupResult;
  const { checkpoint } = initial(setupResult);
  cloud().applyVerifiedBillingUpdate(accountId, { ...entitlement, revision: 2, paidThrough: now + 100 * PAUSE_MS });
  const { intent } = await uploaded(setupResult, checkpoint);
  const { receipt } = await hostedTransfer('activate', { moveId: intent.payload.moveId });
  assert.equal(localTransfer('complete', { receipt }).ok, true);
  const previous = { index: 1, hash: hostingTransferHash(receipt) };

  // A switch that comes after the deadline: the pause closes first and the switch is refused. The closing commits, so
  // a write and a booking go on without any housekeeping, and the refusal is the one stored, byte for byte.
  const stalled = homeFrom(receipt, checkpoint);
  assert.equal(cloud().prepareTransfer(accountId, bookingOf(stalled)).ok, true);
  const { deadline } = await hostedTransfer('pause', { intent: stalled });
  time = deadline + 1;
  const refused = await hostedTransfer('switch', { ready: readyHostingTransfer(stalled, desktop, member,
    { source: cloudKey.publicKey, previous }) });
  assert.equal(refused.error, 'MOVE_CANCELLED');
  assert.equal((await hosted('ack', { seq: 4 }, phone1)).ok, true);
  const crossing = homeFrom(receipt, checkpoint);
  assert.equal(cloud().prepareTransfer(accountId, bookingOf(crossing)).ok, true);
  const stored = await cloud().stop(accountId, bookingOf(stalled));
  assert.equal(encode(stored.outcome.refusal), encode(refused.refusal));

  // A switch that arrives as the deadline is reached, with the clock moving on while the call runs: it decides at one
  // time, the deadline, when the pause is still in time, so the switch commits, and the stop answers that receipt.
  const second = await hostedTransfer('pause', { intent: crossing });
  const ready = readyHostingTransfer(crossing, desktop, member, { source: cloudKey.publicKey, previous });
  time = second.deadline;
  ticking = true;
  const switched = await hostedTransfer('switch', { ready });
  ticking = false;
  assert.equal(switched.ok, true, switched.error);
  assert.deepEqual(await cloud().stop(accountId, bookingOf(crossing)), { ok: true, outcome: {
    moveId: crossing.payload.moveId, direction: 'to-personal', result: 'committed', receipt: switched.receipt } });
  assert.deepEqual(await hostedTransfer('switch', { ready }), { ok: true, receipt: switched.receipt });
});

// The receipts of a long hosting history: after A's upload to a first Cloud, pairs of a move home to B and B's upload to
// a fresh Cloud. Each pair adds two receipts; the last Cloud is the current Hub.
function longHistory(harness, a, checkpoint) {
  const { hubAt, upload, moveHome } = harness;
  const b = hubAt('computer-b');
  let cloud = hubAt('cloud-1', { hostedService: true });
  const receipts = [upload(a, cloud, checkpoint, null)];
  return {
    receipts,
    current: () => cloud,
    add(pairs) {
      for (let i = 0; i < pairs; i++) {
        receipts.push(moveHome(cloud, b, checkpoint, receipts.at(-1)));
        cloud = hubAt('cloud-' + (receipts.length + 1), { hostedService: true });
        receipts.push(upload(b, cloud, checkpoint, receipts.at(-1)));
      }
    },
  };
}
const positionOf = (hub) => hub.open((h) => h.hostingTransfer('status', {}, { device: desktop.device }, now)).state;

test('JS Hub: a former Hub follows 64 receipts in one call, and 66 in bounded batches kept across a restart at the boundary (re-review N3)', (t) => {
  const harness = hostingHubs(t);
  const { hubAt, step, position, intentFor } = harness;
  const a = hubAt('computer-a');
  const checkpoint = holding(a);
  const history = longHistory(harness, a, checkpoint);
  // A second copy of A's database at the same position: the receipt that took the vault to the first Cloud (index 1).
  const late = hubAt('computer-a-late');
  copyFileSync(a.path, late.path);

  // 64 receipts since A's: one call follows them all and receives from the Cloud the last one names.
  history.add(32);
  const sixtyFour = history.receipts.slice(1);
  assert.equal(sixtyFour.length, 64);
  const cloud64 = history.current();
  const first = intentFor(cloud64, a, checkpoint, history.receipts.at(-1));
  assert.deepEqual(step(a, cloud64, 'receive', { moveId: first.payload.moveId, receipts: sixtyFour, membership: member }),
    { ok: true });
  assert.deepEqual(positionOf(a).previous, position(history.receipts.at(-1)));

  // 66: more than one call follows. The whole history in one call is refused and keeps nothing.
  history.add(1);
  const sixtySix = history.receipts.slice(1);
  assert.equal(sixtySix.length, 66);
  const cloud66 = history.current();
  const intent = intentFor(cloud66, late, checkpoint, history.receipts.at(-1));
  const { moveId } = intent.payload;
  assert.equal(step(late, cloud66, 'receive', { moveId, receipts: sixtySix, membership: member }).error, 'BAD_HOSTING_TRANSFER');
  assert.equal(positionOf(late).receipt.payload.index, 1);
  // The first batch is followed and kept, although it ends at an earlier Cloud: nothing compares it with any source yet.
  const batch = sixtySix.slice(0, 64);
  const followed = { ok: true, index: 65, hash: hostingTransferHash(batch.at(-1)), hub: b64(cloud64.key.publicKey) };
  assert.deepEqual(step(late, cloud66, 'follow', { receipts: batch, membership: member }), followed);
  // A restart at the batch boundary (every step reopens the file): the position is the end of the batch, and following
  // the same batch again changes nothing.
  assert.equal(positionOf(late).receipt.payload.index, 65);
  assert.deepEqual(step(late, cloud66, 'follow', { receipts: batch, membership: member }), followed);
  // A receipt only the batch's last one can follow is not received yet: its Cloud is not the current one.
  assert.equal(step(late, cloud66, 'receive', { moveId }).error, 'UNAUTHORIZED');
  // The rest comes with the receive, in history that overlaps the batch: only what follows A's position is verified,
  // and it must end at the Cloud A receives from.
  assert.deepEqual(step(late, cloud66, 'receive', { moveId, receipts: sixtySix, membership: member }), { ok: true });
  assert.deepEqual(positionOf(late).previous, position(history.receipts.at(-1)));
  assert.equal(step(late, cloud66, 'stage', { moveId, hash: blobHash, bytes: blob }).stored, true);
  assert.equal(step(cloud66, late, 'pause', { intent }).paused, true);
  const { ready } = step(late, cloud66, 'ready', { intent, membership: member, checkpoint });
  const { receipt } = step(cloud66, late, 'switch', { ready });
  assert.equal(step(late, cloud66, 'open', { receipt }).ok, true);
  assert.equal(verifyHostingReceipt(receipt, member, { source: cloud66.key.publicKey, destination: late.key.publicKey,
    previous: position(history.receipts.at(-1)) }).index, 68);
});

test('JS Hub: a former Hub that discards an installed copy keeps its position, and finds it again in overlapping history (re-review N4)', (t) => {
  const { hubAt, step, position, intentFor, upload, moveHome } = hostingHubs(t);
  const a = hubAt('computer-a'), b = hubAt('computer-b');
  const [cloud1, cloud2, cloud3] = [1, 2, 3].map((n) => hubAt('cloud-generation-' + n, { hostedService: true }));
  const checkpoint = holding(a);
  const first = upload(a, cloud1, checkpoint, null);
  const second = moveHome(cloud1, b, checkpoint, first);
  const third = upload(b, cloud2, checkpoint, second);
  // A follows 2 and 3, installs the copy and signs ready. Keep wins, and A discards the installed copy on the refusal.
  const intent = intentFor(cloud2, a, checkpoint, third);
  const { moveId } = intent.payload;
  assert.deepEqual(step(a, cloud2, 'receive', { moveId, receipts: [second, third], membership: member }), { ok: true });
  assert.equal(step(a, cloud2, 'stage', { moveId, hash: blobHash, bytes: blob }).stored, true);
  assert.equal(step(cloud2, a, 'pause', { intent }).paused, true);
  assert.ok(step(a, cloud2, 'ready', { intent, membership: member, checkpoint }).ready);
  const { refusal } = step(cloud2, a, 'resume', { moveId });
  assert.deepEqual(step(a, cloud2, 'discard', { moveId, refusal }), { ok: true });
  // After the wipe A has no chain, but it keeps, with the vault, the position it followed and the hosted history.
  const db = new DatabaseSync(a.path);
  try {
    const saved = JSON.parse(db.prepare("SELECT value FROM hub_meta WHERE key = 'hosting_authority'").get().value);
    assert.equal(saved.phase, 'moved');
    assert.deepEqual(saved.receipt, third);
    assert.equal(db.prepare("SELECT value FROM hub_meta WHERE key = 'hosted_history'").get()?.value, '1');
    assert.equal(db.prepare('SELECT COUNT(*) AS n FROM records').get().n, 0);
  } finally { db.close(); }

  // B takes the vault home again and uploads it to a third Cloud before A comes back.
  const fourth = moveHome(cloud2, b, checkpoint, third);
  const fifth = upload(b, cloud3, checkpoint, fourth);
  const again = intentFor(cloud3, a, checkpoint, fifth);
  const back = again.payload.moveId;
  // The latest receipt alone does not continue A's position, and history that forks from A's receipt is refused.
  assert.equal(step(a, cloud3, 'receive', { moveId: back }).error, 'UNAUTHORIZED');
  assert.equal(step(a, cloud3, 'receive', { moveId: back, receipts: [fifth], membership: member }).error, 'BAD_HOSTING_TRANSFER');
  assert.equal(step(a, cloud3, 'receive', { moveId: back, membership: member,
    receipts: [second, { ...third, sourceSignature: third.memberSignature }, fourth, fifth] }).error, 'BAD_HOSTING_TRANSFER');
  // History from A's last completed move overlaps what A followed: A finds its own receipt in it and verifies the rest.
  assert.deepEqual(step(a, cloud3, 'receive', { moveId: back, receipts: [second, third, fourth, fifth], membership: member }),
    { ok: true });
  assert.equal(step(a, cloud3, 'stage', { moveId: back, hash: blobHash, bytes: blob }).stored, true);
  assert.equal(step(cloud3, a, 'pause', { intent: again }).paused, true);
  const { ready } = step(a, cloud3, 'ready', { intent: again, membership: member, checkpoint });
  const { receipt } = step(cloud3, a, 'switch', { ready });
  assert.equal(step(a, cloud3, 'open', { receipt }).ok, true);
  assert.equal(verifyHostingReceipt(receipt, member, { source: cloud3.key.publicKey, destination: a.key.publicKey,
    previous: position(fifth) }).index, 6);
  assert.equal(a.open((hub) => hub.append(seal(w, 'phone1', 1, 1, commands().p[0]), now)).seq, 5);
});

// The second re-review of step 1 (review-notes/astra-rereview2-step1-pr370.md, R3, R7 and R8).

const uploadIntent = (checkpoint, moveId = uuid4()) => authorizeHostingTransfer({
  source: desktop.publicKey, destination: cloudKey.publicKey, member: desktop.device, memberKey: desktop,
  moveId, membership: member, checkpoint, files: inventory([blobHash, blob]),
});

test('Node Cloud: a stop between the preflight and the offer finds the upload, in its own direction only, across reopening (re-review 2 R8)', async (t) => {
  const setupResult = setup(t);
  const { cloud, local, hostedTransfer, localTransfer } = setupResult;
  const { checkpoint } = initial(setupResult);
  const vault = w.create.vault;
  const stop = (moveId, direction, named = vault) => cloud().stop(accountId, { vault: named, moveId, direction });
  const notFound = { ok: false, error: 'NOT_FOUND' };
  const ready = { ok: true, ready: true };
  // Cloud answers the preflight, the computer freezes and signs its offer, and the offer has not reached Cloud yet.
  // Every call here opens Cloud's and the computer's databases again, so what Cloud booked is what it stored.
  const intent = uploadIntent(checkpoint);
  const { moveId } = intent.payload;
  assert.deepEqual(await hostedTransfer('preflight', { intent, membership: member, checkpoint }), ready);
  const { offer } = localTransfer('freeze', { intent });
  // A stop naming the upload as a move home, or naming another vault, signs, records and closes nothing.
  assert.deepEqual(await stop(moveId, 'to-personal'), notFound);
  assert.deepEqual(await stop(moveId, 'to-cloud', 'A'.repeat(22)), notFound);
  // The booking stays: its exact preflight answers the same, and another upload's preflight is not booked beside it.
  assert.deepEqual(await hostedTransfer('preflight', { intent, membership: member, checkpoint }), ready);
  const other = uploadIntent(checkpoint);
  assert.equal((await hostedTransfer('preflight', { intent: other, membership: member, checkpoint })).error, 'MOVE_IN_PROGRESS');
  // The upload's own stop: the signed refusal of the booking, the one evidence the frozen source resumes on.
  const stopped = await stop(moveId, 'to-cloud');
  assert.equal(stopped.outcome.result, 'refused');
  verifyHostingRefusal(stopped.outcome.refusal, { vault, moveId, direction: 'to-cloud', authority: cloudKey.publicKey });
  assert.equal(encode(await stop(moveId, 'to-cloud')), encode(stopped));
  assert.deepEqual(await stop(moveId, 'to-personal'), notFound);
  // The late offer, and any later preflight of the move, are refused for good.
  assert.equal((await hostedTransfer('prepare', { offer, membership: member, checkpoint })).error, 'MOVE_CANCELLED');
  assert.equal((await hostedTransfer('preflight', { intent, membership: member, checkpoint })).error, 'MOVE_CANCELLED');
  // The source resumes on that refusal and takes a new journal write.
  assert.equal(localTransfer('status', {}).state.phase, 'frozen');
  assert.deepEqual(localTransfer('abort', { refusal: stopped.outcome.refusal }), { ok: true });
  assert.equal(localTransfer('status', {}).state.phase, 'active');
  assert.equal(local((hub) => hub.append(seal(w, 'phone1', 1, 1, commands().p[0]), now)).seq, 5);
  // Cloud books the next upload.
  assert.deepEqual(await hostedTransfer('preflight', { intent: other, membership: member, checkpoint }), ready);
});

test('Node Cloud: an upload booked at preflight keeps any vault from being created beside it until it is stopped (final check P2)', async (t) => {
  const setupResult = setup(t);
  const { cloud, hosted, hostedTransfer } = setupResult;
  const { checkpoint } = initial(setupResult);
  const intent = uploadIntent(checkpoint);
  const { moveId } = intent.payload;
  assert.deepEqual(await hostedTransfer('preflight', { intent, membership: member, checkpoint }), { ok: true, ready: true });
  // The booked Hub holds no vault yet, and still no founder may start one there: the booking would be stranded behind it.
  assert.equal((await hosted('createVault', { record: w.create })).error, 'MOVE_IN_PROGRESS');
  // The upload's own stop still finds its booking and signs its refusal.
  const stopped = await cloud().stop(accountId, { vault: w.create.vault, moveId, direction: 'to-cloud' });
  assert.equal(stopped.outcome.result, 'refused');
  // With the booking ended, a vault may be created.
  assert.equal((await hosted('createVault', { record: w.create })).ok, true);
});

test('JS Hub: a source that never froze keeps a refused upload\'s refusal as its end, and a delayed freeze is refused (re-review 2 R7)', async (t) => {
  const setupResult = setup(t);
  const { cloud, local, hostedTransfer, localTransfer } = setupResult;
  const { checkpoint } = initial(setupResult);
  const vault = w.create.vault;
  const stop = (moveId) => cloud().stop(accountId, { vault, moveId, direction: 'to-cloud' });
  // Cloud answers the preflight, and the accounts service stops the upload before the computer froze.
  const intent = uploadIntent(checkpoint);
  const { moveId } = intent.payload;
  assert.deepEqual(await hostedTransfer('preflight', { intent, membership: member, checkpoint }), { ok: true, ready: true });
  const stopped = await stop(moveId);
  assert.equal(stopped.outcome.result, 'refused');
  assert.equal((await hostedTransfer('preflight', { intent, membership: member, checkpoint })).error, 'MOVE_CANCELLED');
  // The source serves: there is nothing to unfreeze. It ends the attempt on the refusal of this vault, move and
  // direction, signed by its pinned destination, and nothing else.
  assert.equal(localTransfer('status', {}).state, null);
  for (const refusal of [refuseHostingTransfer({ vault, moveId, direction: 'to-personal' }, cloudKey),
    refuseHostingTransfer({ vault: 'A'.repeat(22), moveId, direction: 'to-cloud' }, cloudKey),
    refuseHostingTransfer({ vault, moveId, direction: 'to-cloud' }, phone1)]) {
    assert.equal(localTransfer('abort', { refusal }).error, 'BAD_HOSTING_TRANSFER');
  }
  assert.deepEqual(localTransfer('abort', { refusal: stopped.outcome.refusal }), { ok: true });
  assert.deepEqual(localTransfer('abort', { refusal: stopped.outcome.refusal }), { ok: true });
  // A delayed freeze of that move, after reopening the computer's Hub: refused, and the source still serves.
  assert.equal(localTransfer('freeze', { intent }).error, 'MOVE_CANCELLED');
  assert.equal(localTransfer('status', {}).state, null);

  // A refusal of a move the source never froze for, while it is frozen for another move, is no cleanup of either:
  // MOVE_IN_PROGRESS, and nothing is kept.
  const second = uploadIntent(checkpoint);
  assert.equal((await hostedTransfer('preflight', { intent: second, membership: member, checkpoint })).ready, true);
  assert.equal(localTransfer('freeze', { intent: second }).ok, true);
  const third = uploadIntent(checkpoint);
  const thirdRefusal = refuseHostingTransfer({ vault, moveId: third.payload.moveId, direction: 'to-cloud' }, cloudKey);
  assert.equal(localTransfer('abort', { refusal: thirdRefusal }).error, 'MOVE_IN_PROGRESS');
  assert.equal(localTransfer('status', {}).state.offer.payload.moveId, second.payload.moveId);
  assert.deepEqual(localTransfer('abort', { refusal: (await stop(second.payload.moveId)).outcome.refusal }), { ok: true });
  // Nothing was kept for the third move: it still freezes, and resumes on its own refusal.
  assert.equal(localTransfer('freeze', { intent: third }).ok, true);
  assert.deepEqual(localTransfer('abort', { refusal: thirdRefusal }), { ok: true });
  assert.equal(local((hub) => hub.append(seal(w, 'phone1', 1, 1, commands().p[0]), now)).seq, 5);
});

test('JS Hub: follow on a Hub serving a vault it never moved answers MOVE_IN_PROGRESS; an empty store has no position (re-review 2 R3)', (t) => {
  const { hubAt, step } = hostingHubs(t);
  const a = hubAt('computer-a');
  holding(a);
  const status = () => a.open((hub) => hub.hostingTransfer('status', {}, { device: desktop.device }, now));
  // A vault created here and never moved: no authority state, head 4. It serves, so it follows nothing.
  assert.deepEqual(status(), { ok: true, state: null, head: 4 });
  assert.deepEqual(step(a, a, 'follow', { receipts: [], membership: member }), { ok: false, error: 'MOVE_IN_PROGRESS' });
  assert.deepEqual(step(a, a, 'follow', { receipts: [{}], membership: member }), { ok: false, error: 'MOVE_IN_PROGRESS' });
  assert.deepEqual(status(), { ok: true, state: null, head: 4 });
  assert.equal(a.open((hub) => hub.append(seal(w, 'phone1', 1, 1, commands().p[0]), now)).seq, 5);
  // A store with no vault and no receipt has no position to follow from.
  const empty = hubAt('empty');
  assert.deepEqual(step(empty, a, 'follow', { receipts: [], membership: member }), { ok: false, error: 'BAD_REQUEST' });
});

// The review of #335 to #344 at c03aca4f (review-notes/astra-review-stack-335-344.md).

// Another vault of the same length as `member` (three records, one epoch), founded by the same desktop with another nonce,
// with phone2 where `member` has phone1, and its checkpoint at head 3 by the desktop.
function otherVault(tag) {
  const create = createRecord({ key: desktop, nonce: label('other-vault:' + tag).subarray(0, 16) });
  const { vault } = create;
  const addKit = addRecord({ vault, prev: create, index: 2, epoch: 1, signerKey: desktop, publicKey: recovery.publicKey,
    role: 'recovery', vaultKey: w.K[1], ephemeral: w.eph('other-kit-' + tag) });
  const addPhone = addRecord({ vault, prev: addKit, index: 3, epoch: 1, signerKey: desktop, publicKey: w.k.phone2.publicKey,
    role: 'member', vaultKey: w.K[1], ephemeral: w.eph('other-phone-' + tag) });
  const snapshot = sealSnapshot({ vaultKey: w.K[1], vault, device: desktop.device, key: desktop, upTo: 3, keyEpoch: 1,
    membershipIndex: 3, deviceSeqs: {}, state: serializeState(newState()), nonce: fixedNonce('other-vault:' + tag) });
  return { vault, membership: [create, addKit, addPhone], snapshot };
}
const cloudFile = (directory) => join(directory, 'cloud', sha256(Buffer.from(accountId)).toString('hex') + '.sqlite');
const editCloud = (directory, sql, ...values) => {
  const db = new DatabaseSync(cloudFile(directory));
  try { db.prepare(sql).run(...values); } finally { db.close(); }
};

test('JS Hub: a connection kept open across a discard and a seed of another vault of the same length uses the stored chain (P1)', (t) => {
  const directory = mkdtempSync(join(tmpdir(), 'crescent-hosting-stale-chain-'));
  const path = join(directory, 'computer.sqlite');
  // Two live connections to one personal Hub's database.
  const held = new SqliteHub(path), other = new SqliteHub(path);
  // Closed first: Windows does not delete an open database.
  t.after(() => { held.close(); other.close(); rmSync(directory, { recursive: true, force: true }); });
  const source = key('stale-chain-source'), destination = key('stale-chain-destination');
  const vault = w.create.vault;
  const step = (hub, operation, input) => hub.hostingTransfer(operation, input,
    { hubKey: destination, peerKey: source.publicKey, device: desktop.device, vault }, now);
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'stale-chain-a');
  const intent = authorizeHostingTransfer({ source: source.publicKey, destination: destination.publicKey,
    member: desktop.device, memberKey: desktop, moveId: uuid4(), membership: member, checkpoint, files: [] });
  const { moveId } = intent.payload;
  // The kept connection receives vault A's move home and installs it at ready: it holds A's three-record chain.
  assert.deepEqual(step(held, 'receive', { moveId }), { ok: true });
  assert.ok(step(held, 'ready', { intent, membership: member, checkpoint }).ready);
  assert.equal(held.bootstrap(phone1.device, now).head, 3);
  // The other connection drops the copy on the source's signed refusal and seeds vault B, also three records long.
  const refusal = refuseHostingTransfer({ vault, moveId, direction: 'to-personal' }, source);
  assert.deepEqual(step(other, 'discard', { moveId, refusal }), { ok: true });
  const b = otherVault('stale-chain');
  assert.equal(other.seed(b, now).ok, true);
  // The kept connection answers from B's chain: A's queued write is refused, and B's journal is unchanged.
  const queued = seal(w, 'phone1', 1, 1, commands().p[0]);
  assert.equal(held.append(queued, now).error, 'UNAUTHORIZED');
  assert.equal(held.bootstrap(phone1.device, now).error, 'UNAUTHORIZED');
  assert.deepEqual(held.bootstrap(w.k.phone2.device, now).membership, b.membership);
  assert.deepEqual(other.pull(w.k.phone2.device, 3, 100, now), { ok: true, head: 3, compactedThrough: 3, entries: [] });
  assert.equal(held.memberForAuthentication(phone1.device), null);
});

test('JS Hub: a seed is refused while an upload is booked, until its refusal ends the booking (P2 seed vs preflight)', (t) => {
  const { holder, empty, from, to, second, vault, checkpoint, intentFor } = twoHubs(t);
  const intent = intentFor();
  const { moveId } = intent.payload;
  // The empty Hub books the upload at preflight, and its source freezes before the offer arrives.
  assert.deepEqual(to('preflight', { intent, membership: member, checkpoint }), { ok: true, ready: true });
  assert.ok(from('freeze', { intent }).offer);
  const b = otherVault('seed-vs-booking');
  assert.equal(empty((hub) => hub.seed(b, now)).error, 'MOVE_IN_PROGRESS');
  assert.equal(empty((hub) => hub.bootstrap(w.k.phone2.device, now)).ok, false);
  // The booked vault's refusal is still signed, and the source resumes on it.
  const { refusal } = to('refuse', { moveId });
  verifyHostingRefusal(refusal, { vault, moveId, direction: 'to-cloud', authority: second.publicKey });
  assert.deepEqual(from('abort', { refusal }), { ok: true });
  assert.equal(holder((hub) => hub.append(seal(w, 'phone1', 1, 1, commands().p[0]), now)).seq, 5);
  // With the booking ended, the seed goes ahead.
  assert.equal(empty((hub) => hub.seed(b, now)).ok, true);
  assert.deepEqual(to('refuse', { moveId }), { ok: true, refusal });
});

test('Node Cloud: a retried stop is answered from the outcome of its own vault, whatever is booked since (P2 later booking)', async (t) => {
  const setupResult = setup(t);
  const { cloud, hostedTransfer, localTransfer } = setupResult;
  const { checkpoint } = initial(setupResult);
  const vault = w.create.vault;
  const notFound = { ok: false, error: 'NOT_FOUND' };
  const stop = (moveId, named) => cloud().stop(accountId, { vault: named, moveId, direction: 'to-cloud' });
  // Upload A is booked and its source freezes; the stop is signed and stored, and its reply is lost.
  const intent = uploadIntent(checkpoint);
  const { moveId } = intent.payload;
  assert.deepEqual(await hostedTransfer('preflight', { intent, membership: member, checkpoint }), { ok: true, ready: true });
  assert.ok(localTransfer('freeze', { intent }).offer);
  const stopped = await stop(moveId, vault);
  assert.equal(stopped.outcome.result, 'refused');
  // With nothing booked, a retry naming another vault is not given A's refusal.
  const b = otherVault('later-booking');
  assert.deepEqual(await stop(moveId, b.vault), notFound);
  // Cloud books an upload of vault B. The retry of A's stop still answers A's stored refusal, byte for byte, and only A's.
  const upload = authorizeHostingTransfer({ source: desktop.publicKey, destination: cloudKey.publicKey, member: desktop.device,
    memberKey: desktop, moveId: uuid4(), membership: b.membership, checkpoint: b.snapshot, files: [] });
  assert.deepEqual(await hostedTransfer('preflight', { intent: upload, membership: b.membership, checkpoint: b.snapshot }),
    { ok: true, ready: true });
  assert.equal(encode(await stop(moveId, vault)), encode(stopped));
  assert.deepEqual(await stop(moveId, b.vault), notFound);
  // The frozen source resumes on it; B's booking is untouched and still stops as B's.
  assert.deepEqual(localTransfer('abort', { refusal: stopped.outcome.refusal }), { ok: true });
  assert.equal((await stop(upload.payload.moveId, b.vault)).outcome.result, 'refused');
});

test('Node Cloud: a staged file damaged where it is kept is replaced by the copy\'s retry within a full inventory (P2 damaged staged file)', async (t) => {
  const { copyAndSwitchHosting } = await import('../../protocol/src/hosting-copy.mjs');
  const setupResult = setup(t);
  const { local, hosted, hostedTransfer, localTransfer, directory } = setupResult;
  const { checkpoint } = initial(setupResult);
  const intent = uploadIntent(checkpoint);
  const saved = new Map();
  const progress = { read: (id) => saved.get(id), write: (id, cursor) => saved.set(id, cursor) };
  const source = {
    publicKey: desktop.publicKey,
    transfer: localTransfer,
    listBlobs: (after, limit) => local((hub) => hub.listBlobs(desktop.device, after, limit)),
    getBlob(hash) {
      const file = local((hub) => hub.getBlob(desktop.device, hash));
      return file.ok ? { ...file, bytes: Buffer.from(file.bytes, 'base64') } : file;
    },
  };
  // The only file of the inventory is staged, then its stored bytes are damaged; its row and the counters stay.
  let damage = true;
  const target = {
    publicKey: cloudKey.publicKey,
    async transfer(operation, input) {
      if (damage && operation === 'activate') {
        damage = false;
        editCloud(directory, 'UPDATE hosting_files SET body = ? WHERE hash = ?', Buffer.alloc(blob.length), blobHash);
      }
      return hostedTransfer(operation, input);
    },
  };
  const copy = () => copyAndSwitchHosting({ source, target, intent, membership: member, checkpoint, progress });
  assert.deepEqual(await copy(), { ok: false, error: 'BAD_HOSTING_TRANSFER', phase: 'activate' });
  assert.equal(saved.get(intent.payload.moveId), '');
  // The retry stages the file again: one of one items is staged already, and it is replaced rather than added.
  assert.equal((await copy()).ok, true);
  assert.equal(localTransfer('status', {}).state.phase, 'moved');
  assert.equal((await hosted('getBlob', { hash: blobHash })).bytes, blob.toString('base64'));
});

test('Node Cloud: a lapsed vault\'s export checkpoint is stored at the byte limit, with an acknowledgement behind, and counted (P2 lapsed export)', async (t) => {
  const setupResult = setup(t);
  const { cloud, hosted, hostedTransfer, localTransfer, directory } = setupResult;
  const { checkpoint } = initial(setupResult);
  cloud().applyVerifiedBillingUpdate(accountId, { ...entitlement, revision: 2, paidThrough: now + 100 * PAUSE_MS });
  const { intent } = await uploaded(setupResult, checkpoint);
  const { receipt } = await hostedTransfer('activate', { moveId: intent.payload.moveId });
  assert.equal(localTransfer('complete', { receipt }).ok, true);
  // phone1 writes and never acknowledges it, and the vault lapses at its byte limit.
  assert.equal((await hosted('append', { envelope: seal(w, 'phone1', 1, 1, commands().p[0]) }, phone1)).seq, 5);
  cloud().applyVerifiedBillingUpdate(accountId, { ...entitlement, revision: 3, state: 'lapsed' });
  editCloud(directory, 'UPDATE hosted_account SET used_bytes = ? WHERE id = 1', PLANS.cloud.bytes);
  // The booked member's export checkpoint at the current head, larger than the one it replaces.
  const exported = snapshotOf(w, 'desktop', 5, 1, 3, { [desktop.device]: 1, [phone1.device]: 1 }, [
    { command: commands().d[0], device: desktop.device, seq: 4 }, { command: commands().p[0], device: phone1.device, seq: 5 },
  ], 'lapsed-export-full');
  const grows = Buffer.byteLength(encode(exported)) - Buffer.byteLength(encode(checkpoint));
  assert.ok(grows > 0);
  const kept = homeFrom(receipt, exported);
  assert.equal(cloud().prepareTransfer(accountId, bookingOf(kept)).ok, true);
  assert.equal((await hosted('putSnapshot', { snapshot: exported })).stored, true);
  assert.equal((await hosted('status', {})).bytes, PLANS.cloud.bytes + grows);
  // It is the checkpoint the move home pauses at.
  assert.equal((await hostedTransfer('pause', { intent: kept })).paused, true);
});

test('Node Cloud: a downgrade while an upload is staging limits each next file to the current plan, as at the Worker (P2 downgrade)', async (t) => {
  const setupResult = setup(t);
  const { cloud, hostedTransfer, directory } = setupResult;
  const { checkpoint } = initial(setupResult);
  cloud().applyVerifiedBillingUpdate(accountId, { ...entitlement, revision: 2, plan: 'cloud-plus' });
  // An inventory of about 1.26 GB: the real file and 100 more of 12 MiB, which fits Cloud Plus but not Cloud.
  const filler = Array.from({ length: 100 }, (_, i) => ({ hash: sha256(Buffer.from('filler ' + i)).toString('hex'),
    bytes: 12 * 1024 * 1024 }));
  const files = [...inventory([blobHash, blob]), ...filler].sort((a, b) => a.hash < b.hash ? -1 : 1);
  const intent = authorizeHostingTransfer({ source: desktop.publicKey, destination: cloudKey.publicKey, member: desktop.device,
    memberKey: desktop, moveId: uuid4(), membership: member, checkpoint, files });
  const { moveId } = intent.payload;
  const offer = offerHostingTransfer(intent, desktop, member, { destination: cloudKey.publicKey });
  assert.equal((await hostedTransfer('prepare', { offer, membership: member, checkpoint })).staged, true);
  cloud().applyVerifiedBillingUpdate(accountId, { ...entitlement, revision: 3, plan: 'cloud' });
  // Stand in for the files staged before the downgrade: one byte more than Cloud leaves for this file is refused...
  const room = PLANS.cloud.bytes - Buffer.byteLength(encode(checkpoint)) - blob.length;
  editCloud(directory, 'UPDATE hosting_bundle SET bytes = ? WHERE id = 1', room + 1);
  assert.equal((await hostedTransfer('stage', { moveId, hash: blobHash, bytes: blob })).error, 'STORAGE_FULL');
  // ...and exactly the room left is taken.
  editCloud(directory, 'UPDATE hosting_bundle SET bytes = ? WHERE id = 1', room);
  assert.equal((await hostedTransfer('stage', { moveId, hash: blobHash, bytes: blob })).stored, true);
});

test('JS Hub: an installed copy\'s files must fit the Hub\'s file quota, at ready and at activation (P2 move home past the quota)', (t) => {
  const { holder, empty, from, to, checkpoint, intentFor } = twoHubs(t);
  assert.equal(empty((hub) => hub.setBlobQuota(blob.length - 1, now)).ok, true);
  // A move home to the empty Hub: the copy is staged, the source pauses, and ready is refused before it is signed.
  const intent = intentFor();
  const { moveId } = intent.payload;
  assert.deepEqual(to('receive', { moveId }), { ok: true });
  assert.equal(to('stage', { moveId, hash: blobHash, bytes: blob }).stored, true);
  assert.equal(from('pause', { intent }).paused, true);
  assert.equal(to('ready', { intent, membership: member, checkpoint }).error, 'STORAGE_FULL');
  assert.equal(empty((hub) => hub.bootstrap(desktop.device, now)).ok, false);
  assert.equal(to('status', {}).state.phase, 'receiving');
  // The move ends on the source's refusal, and the copy goes.
  const { refusal } = from('resume', { moveId });
  assert.deepEqual(to('discard', { moveId, refusal }), { ok: true });

  // An upload to the same Hub: its activation is refused while the file does not fit, and goes ahead once it does.
  const uploadTo = () => {
    const upload = intentFor();
    const { moveId: id } = upload.payload;
    const { offer } = from('freeze', { intent: upload });
    assert.equal(to('prepare', { offer, membership: member, checkpoint }).staged, true);
    assert.equal(to('stage', { moveId: id, hash: blobHash, bytes: blob }).stored, true);
    return { id, activated: to('activate', { moveId: id }) };
  };
  const refused = uploadTo();
  assert.equal(refused.activated.error, 'STORAGE_FULL');
  assert.equal(empty((hub) => hub.bootstrap(desktop.device, now)).ok, false);
  assert.deepEqual(from('abort', { refusal: to('refuse', { moveId: refused.id }).refusal }), { ok: true });
  assert.equal(empty((hub) => hub.setBlobQuota(blob.length, now)).ok, true);
  assert.equal(uploadTo().activated.ok, true);
  assert.equal(empty((hub) => hub.getBlob(desktop.device, blobHash)).bytes, blob.toString('base64'));
  assert.equal(holder((hub) => hub.append(seal(w, 'phone1', 1, 1, commands().p[0]), now)).error, 'MOVE_IN_PROGRESS');
});
