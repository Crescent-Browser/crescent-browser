// Copyright 2026 Crescent Authors. MIT License.
import { createHash } from 'node:crypto';
import { b64, unb64 } from '../../src/b64.mjs';
import { applyCommand, newState, stateHash } from '../../src/model.mjs';
import { signingBytes, sealCommand } from '../../src/envelope.mjs';
import { recordHash } from '../../src/membership.mjs';
import { sign } from '../../src/crypto.mjs';
import { RefHub } from '../../src/refhub.mjs';
import { bootstrapClient, faultyHub, runScenario } from '../../src/hubdriver.mjs';
import { VAULT, hexOf, fixedNonce, cmd, pin } from './fixtures.mjs';
import { commands, seal, snapshotOf, world } from './world.mjs';

const DAY = 24 * 60 * 60 * 1000;

export function hub() {
  const w = world();
  const c = commands();
  const { k } = w;
  const r = { create: w.create, addRecovery: w.addRecovery, addPhone1: w.addPhone1, addPhone2: w.addPhone2, revokeAfterPhone1: w.revokeAfterPhone1, addPhone2AfterRevoke: w.addPhone2AfterRevoke, addPhoneNoRecovery: w.addPhoneNoRecovery, restorePhone2: w.restorePhone2 };
  const e = {};
  c.d.forEach((cm, i) => { e[`d${i + 1}`] = seal(w, 'desktop', 1, i + 1, cm); });
  c.p.forEach((cm, i) => { e[`p${i + 1}`] = seal(w, 'phone1', 1, i + 1, cm); });
  e.d2alt = seal(w, 'desktop', 1, 2, c.d[1], 0, 'alt');                    // same deviceSeq and command, other nonce and signature
  e.d3e2 = seal(w, 'desktop', 2, 3, c.d[2]);                               // sealed again under epoch 2
  e.d4e2 = seal(w, 'desktop', 2, 4, c.d[3]);
  e.d5e2 = seal(w, 'desktop', 2, 5, c.d[4]);
  e.d6e2 = seal(w, 'desktop', 2, 6, c.d[5]);
  e.q1e2 = seal(w, 'phone2', 2, 1, cmd('q-1', [pin('pin-q1', 'home', 'https://example.com/q1', 'Phone 2')]));
  e.p5 = seal(w, 'phone1', 1, 5, cmd('p-5', [pin('pin-p5', 'home', 'https://example.com/p5', 'Phone 5')]));
  e.p1BadSig = { ...e.p1, ciphertext: Buffer.from(unb64(e.p1.ciphertext).map((b, i) => (i === 3 ? b ^ 1 : b))).toString('base64') };
  e.d1Extra = { ...e.d1, url: 'https://example.com' };
  e.d1V3 = { ...e.d1, v: 3 };
  e.d1ShortNonce = { ...e.d1, nonce: b64(Buffer.alloc(11, 1)) };
  e.wrongVault = sealCommand({ vaultKey: w.K[1], vault: 'AAAAAAAAAAAAAAAAAAAAAA', device: k.desktop.device, key: k.desktop, deviceSeq: 1, keyEpoch: 1, baseSeq: 0, command: cmd('w-1', [pin('pin-w', 'home', 'https://example.com/w', 'W')]) });
  e.stranger1 = sealCommand({ vaultKey: w.K[1], vault: VAULT, device: k.stranger.device, key: k.stranger, deviceSeq: 1, keyEpoch: 1, baseSeq: 0, command: cmd('s-1', [pin('pin-s', 'home', 'https://example.com/s', 'S')]) });
  e.recovery1 = sealCommand({ vaultKey: w.K[1], vault: VAULT, device: k.recovery.device, key: k.recovery, deviceSeq: 1, keyEpoch: 1, baseSeq: 0, command: cmd('r-1', [pin('pin-r', 'home', 'https://example.com/r', 'R')]) });
  // A command that needs a newer reader (sealed and signed correctly): the Hub stores it, a v2 replica stops there.
  e.d4Future = sealCommand({ vaultKey: w.K[1], vault: VAULT, device: k.desktop.device, key: k.desktop, deviceSeq: 4, keyEpoch: 1, baseSeq: 0, minReaderVersion: 3, command: c.d[3], nonce: fixedNonce('desktop:future:4') });
  // Authenticated but not a valid command (an unknown actor type): the Hub cannot see that, every replica must consume the seq and go on.
  e.d3Invalid = sealCommand({ vaultKey: w.K[1], vault: VAULT, device: k.desktop.device, key: k.desktop, deviceSeq: 3, keyEpoch: 1, baseSeq: 0, unchecked: true, nonce: fixedNonce('desktop:invalid:3'),
    command: { v: 2, id: 'd-3', actor: { type: 'robot' }, cause: 'cause-d-3', ops: c.d[2].ops } });
  { // an envelope that claims phone1 but is signed by the desktop key
    const claim = { ...e.p1, signature: '' };
    e.p1WrongKey = { ...claim, signature: b64(sign(k.desktop.privateKey, k.desktop.publicKey, signingBytes(claim))) };
  }
  // Snapshots. Journal after the lifecycle below: membership entries at seq 1..3, then d1..d5 at seq 4..8.
  const applied = (n) => c.d.slice(0, n).map((cm, i) => ({ command: cm, seq: 4 + i, device: k.desktop.device }));
  const s = {};
  const desk = { [k.desktop.device]: 5 };
  s.snap8 = snapshotOf(w, 'desktop', 8, 1, 3, desk, applied(5), 'snap8');
  s.snap6 = snapshotOf(w, 'desktop', 6, 1, 3, { [k.desktop.device]: 3 }, applied(3), 'snap6');
  s.snap8Tampered = { ...s.snap8, upTo: 7 };
  s.snapBeyond = snapshotOf(w, 'desktop', 99, 1, 3, desk, applied(5), 'beyond');
  s.snapStranger = snapshotOf(w, 'stranger', 8, 1, 3, desk, applied(5), 'stranger');
  s.snapEpoch2 = snapshotOf(w, 'desktop', 8, 2, 3, desk, applied(5), 'epoch2');
  s.snapRecovery = snapshotOf(w, 'recovery', 8, 1, 3, desk, applied(5), 'recovery');            // written by the Recovery Kit key
  s.snapBadIndex = snapshotOf(w, 'desktop', 8, 1, 2, desk, applied(5), 'badindex');             // two records at or before seq 8, not three
  s.snapNoCounters = (() => { const { deviceSeqs, ...rest } = s.snap8; return rest; })();       // signed but structurally incomplete
  s.snapUnknownDevice = snapshotOf(w, 'desktop', 8, 1, 3, { ...desk, [k.stranger.device]: 1 }, applied(5), 'unknowndevice');
  // After phone1 is revoked: d1 d2 (desktop) p1 (phone1) at seq 4 5 6, the revocation at seq 7 (epoch 2), d3 at epoch 2 at seq 8; the chain then has four records.
  const afterRotation = [
    { command: c.d[0], seq: 4, device: k.desktop.device }, { command: c.d[1], seq: 5, device: k.desktop.device },
    { command: c.p[0], seq: 6, device: k.phone1.device }, { command: c.d[2], seq: 8, device: k.desktop.device },
  ];
  const rotated = { [k.desktop.device]: 3 }; // phone1 wrote too, but it is revoked at the checkpoint: its counter is not carried (SPEC 3.5)
  s.snapE2 = snapshotOf(w, 'desktop', 8, 2, 4, rotated, afterRotation, 'e2at8');
  s.snapE2Early = snapshotOf(w, 'desktop', 6, 2, 3, { [k.desktop.device]: 2 }, afterRotation.slice(0, 3), 'e2at6'); // does not cover the start of epoch 2 (seq 7)
  // A newer client folded d4Future (minReaderVersion 3) into its state and snapshotted it: the snapshot carries the floor.
  s.snapFutureLow = snapshotOf(w, 'desktop', 7, 1, 3, { [k.desktop.device]: 4 }, c.d.slice(0, 4).map((cm, i) => ({ command: cm, seq: 4 + i, device: k.desktop.device })), 'futurelow', 2); // understates the floor
  s.snapFuture = snapshotOf(w, 'desktop', 7, 1, 3, { [k.desktop.device]: 4 }, c.d.slice(0, 4).map((cm, i) => ({ command: cm, seq: 4 + i, device: k.desktop.device })), 'future', 3);
  // Counters that do not match the journal: too high / missing (signed, structurally fine).
  s.snapCountersHigh = snapshotOf(w, 'desktop', 8, 1, 3, { [k.desktop.device]: 6 }, applied(5), 'high');
  s.snapCountersMissing = snapshotOf(w, 'desktop', 8, 1, 3, {}, applied(5), 'missing');
  // Written by a phone that joined after the checkpoint it claims: not a member of the chain as of membershipIndex 3.
  s.snapLateAuthor = snapshotOf(w, 'phone2', 8, 1, 3, desk, applied(5), 'lateauthor');
  const fixtures = { r, e, s, chain3: [r.create, r.addRecovery, r.addPhone1], chain4: [r.create, r.addRecovery, r.addPhone1, r.revokeAfterPhone1] };

  const T0 = 1_000_000;
  const scenarios = [];
  const bring = [ // vault, Recovery Kit member, phone: seq 1..3
    { call: 'append', args: [{ $ref: 'e.d1' }], expect: { ok: false, error: 'NOT_FOUND' } },
    { call: 'compact', args: [], expect: { ok: false, error: 'NOT_FOUND' } },
    { call: 'createVault', args: [{ $ref: 'r.create' }], now: T0, expect: { ok: true, seq: 1, epoch: 1 } },
    { call: 'createVault', args: [{ $ref: 'r.create' }], now: T0, expect: { ok: false, error: 'BAD_MEMBERSHIP' } },
    { call: 'appendMember', args: [{ $ref: 'r.addPhoneNoRecovery' }], now: T0, expect: { ok: false, error: 'RECOVERY_REQUIRED' } },
    { call: 'appendMember', args: [{ $ref: 'r.addRecovery' }], now: T0, expect: { ok: true, seq: 2, epoch: 1 } },
    { call: 'appendMember', args: [{ $ref: 'r.addPhone1' }], now: T0, expect: { ok: true, seq: 3, epoch: 1 } },
  ];
  const six = ['d1', 'd2', 'd3', 'd4', 'd5', 'd6'].map((n, i) => ({ call: 'append', args: [{ $ref: `e.${n}` }], now: T0, expect: { ok: true, seq: 4 + i } }));
  scenarios.push({
    name: 'journal-basics',
    description: 'Membership records and commands share one journal order. A command is accepted once; a byte-identical retry gets the original receipt; deviceSeq has no gaps; each device counts for itself.',
    steps: [...bring,
      { call: 'append', args: [{ $ref: 'e.d1' }], now: T0, expect: { ok: true, seq: 4, duplicate: false } },
      { call: 'append', args: [{ $ref: 'e.d1' }], now: T0, expect: { ok: true, seq: 4, duplicate: true } },
      { call: 'append', args: [{ $ref: 'e.d3e2' }], now: T0, expect: { ok: false, error: 'EPOCH_STALE', epoch: 1 } },
      { call: 'append', args: [{ $ref: 'e.d1' }], now: T0, expect: { ok: true, seq: 4, duplicate: true } },
      { call: 'append', args: [{ $ref: 'e.p2' }], now: T0, expect: { ok: false, error: 'DEVICE_SEQ_GAP', expected: 1 } },
      { call: 'append', args: [{ $ref: 'e.p1' }], now: T0, expect: { ok: true, seq: 5, duplicate: false } },
      { call: 'append', args: [{ $ref: 'e.d2' }], now: T0, expect: { ok: true, seq: 6, duplicate: false } },
      { call: 'append', args: [{ $ref: 'e.d2alt' }], now: T0, expect: { ok: false, error: 'COMMAND_REUSED' } },
      { call: 'append', args: [{ $ref: 'e.d4' }], now: T0, expect: { ok: false, error: 'DEVICE_SEQ_GAP', expected: 3 } },
      { call: 'append', args: [{ $ref: 'e.d3e2' }], now: T0, expect: { ok: false, error: 'EPOCH_STALE' } },
      { call: 'pull', args: ['$desktop', 0, 100], now: T0, expect: { ok: true, head: 6, compactedThrough: 0, entries: [[1, 'member'], [2, 'member'], [3, 'member'], [4, 'op'], [5, 'op'], [6, 'op']] } },
      { call: 'pull', args: ['$phone1', 4, 100], now: T0, expect: { ok: true, entries: [[5, 'op'], [6, 'op']] } },
      { call: 'pull', args: ['$phone1', 0, 2], now: T0, expect: { ok: true, entries: [[1, 'member'], [2, 'member']] } },
      { call: 'pull', args: ['$phone1', 0, 0], now: T0, expect: { ok: false, error: 'BAD_REQUEST' } },
      { call: 'pull', args: ['$stranger', 0, 10], now: T0, expect: { ok: false, error: 'UNAUTHORIZED' } },
      { call: 'ack', args: ['$phone1', 99], now: T0, expect: { ok: false, error: 'BAD_REQUEST' } },
      { call: 'ack', args: ['$phone1', 6], now: T0, expect: { ok: true, acked: 6 } },
      { call: 'ack', args: ['$phone1', 2], now: T0, expect: { ok: true, acked: 6 } },
    ],
  });
  scenarios.push({
    name: 'envelope-checks',
    description: 'What the Hub refuses before it assigns a seq: bad structure, unsupported version, wrong vault, unknown device, a signature that is not the claimed device\'s.',
    steps: [...bring,
      { call: 'append', args: [{ $ref: 'e.d1Extra' }], now: T0, expect: { ok: false, error: 'BAD_ENVELOPE' } },
      { call: 'append', args: [{ $ref: 'e.d1V3' }], now: T0, expect: { ok: false, error: 'VERSION_UNSUPPORTED' } },
      { call: 'append', args: [{ $ref: 'e.d1ShortNonce' }], now: T0, expect: { ok: false, error: 'BAD_ENVELOPE' } },
      { call: 'append', args: [{ $ref: 'e.wrongVault' }], now: T0, expect: { ok: false, error: 'UNAUTHORIZED' } },
      { call: 'append', args: [{ $ref: 'e.stranger1' }], now: T0, expect: { ok: false, error: 'UNAUTHORIZED' } },
      { call: 'append', args: [{ $ref: 'e.p1BadSig' }], now: T0, expect: { ok: false, error: 'BAD_SIGNATURE' } },
      { call: 'append', args: [{ $ref: 'e.p1WrongKey' }], now: T0, expect: { ok: false, error: 'BAD_SIGNATURE' } },
      { call: 'pull', args: ['$desktop', 3, 10], now: T0, expect: { ok: true, head: 3, entries: [] } },
      { call: 'append', args: [{ $ref: 'e.p1' }], now: T0, expect: { ok: true, seq: 4, duplicate: false } },
    ],
  });
  scenarios.push({
    name: 'recovery-member-does-not-write',
    description: 'The Recovery Kit key is a member for reading and for restoring a device, never an ordinary writer: its envelopes and snapshots are refused, its pulls, acks and bootstrap work (SPEC 4.4).',
    steps: [...bring,
      { call: 'append', args: [{ $ref: 'e.recovery1' }], now: T0, expect: { ok: false, error: 'UNAUTHORIZED' } },
      { call: 'append', args: [{ $ref: 'e.d1' }], now: T0, expect: { ok: true, seq: 4 } },
      { call: 'putSnapshot', args: [{ $ref: 's.snapRecovery' }], now: T0, expect: { ok: false, error: 'UNAUTHORIZED' } },
      { call: 'pull', args: ['$recovery', 0, 100], now: T0, expect: { ok: true, head: 4, entries: [[1, 'member'], [2, 'member'], [3, 'member'], [4, 'op']] } },
      { call: 'ack', args: ['$recovery', 4], now: T0, expect: { ok: true, acked: 4 } },
      { call: 'bootstrap', args: ['$recovery'], now: T0, expect: { ok: true, epoch: 1, head: 4, after: 0, membership: 3, wrapEpochs: [1], snapshotUpTo: null } },
    ],
  });
  scenarios.push({
    name: 'future-reader-is-opaque-to-the-hub',
    description: 'A command with minReaderVersion 3 is stored like any other (the Hub never opens commands). A v2 replica that meets it stops there: it applies nothing from that entry on and its cursor stays below it, so it acknowledges nothing it did not apply (SPEC 3, 12).',
    steps: [...bring,
      ...['d1', 'd2', 'd3'].map((n, i) => ({ call: 'append', args: [{ $ref: `e.${n}` }], now: T0, expect: { ok: true, seq: 4 + i } })),
      { call: 'append', args: [{ $ref: 'e.d4Future' }], now: T0, expect: { ok: true, seq: 7, duplicate: false } },
      { call: 'append', args: [{ $ref: 'e.d5' }], now: T0, expect: { ok: true, seq: 8, duplicate: false } },
    ],
    flows: [{ device: '$phone1', as: 'phone1', anchor: 'r.addPhone1', readerVersion: 2, expect: { ok: true, cursor: 6, blocked: { seq: 7, code: 'UPDATE_REQUIRED' }, stateHash: '#d1-d3' } }],
  });
  // Two small sealed files (opaque bytes to the Hub) and their hashes.
  const fileA = Buffer.from('crescent sealed file A: nonce, ciphertext and tag stand in here');
  const fileB = Buffer.from('crescent sealed file B');
  fixtures.blobs = {
    a: fileA.toString('base64'), aHash: createHash('sha256').update(fileA).digest('hex'),
    b: fileB.toString('base64'), bHash: createHash('sha256').update(fileB).digest('hex'),
  };
  const listed = [{ hash: fixtures.blobs.aHash, bytes: fileA.length }, { hash: fixtures.blobs.bHash, bytes: fileB.length }].sort((x, y) => (x.hash < y.hash ? -1 : 1));
  scenarios.push({
    name: 'blobs',
    description: 'Sealed snapshot files beside the journal (SPEC 6.9, 8.8): an active member-role device puts, gets, lists (a page at a time, by hash) and deletes them by SHA-256; the Hub checks the hash, acknowledges a file it already has, and refuses past its room (STORAGE_FULL, the host\'s setting). The recovery key and revoked or unknown devices may not use them. Files are not journal entries: the head does not move.',
    steps: [...bring,
      { call: 'putBlob', args: ['$desktop', { $ref: 'blobs.aHash' }, { $ref: 'blobs.a' }], now: T0, expect: { ok: true, stored: true } },
      { call: 'putBlob', args: ['$desktop', { $ref: 'blobs.aHash' }, { $ref: 'blobs.a' }], now: T0, expect: { ok: true, stored: false } },
      { call: 'putBlob', args: ['$phone1', { $ref: 'blobs.bHash' }, { $ref: 'blobs.a' }], now: T0, expect: { ok: false, error: 'BLOB_MISMATCH' } },
      { call: 'putBlob', args: ['$phone1', 'NOT-A-HASH', { $ref: 'blobs.b' }], now: T0, expect: { ok: false, error: 'BAD_REQUEST' } },
      { call: 'putBlob', args: ['$phone1', { $ref: 'blobs.bHash' }, ''], now: T0, expect: { ok: false, error: 'BAD_REQUEST' } },
      { call: 'putBlob', args: ['$recovery', { $ref: 'blobs.bHash' }, { $ref: 'blobs.b' }], now: T0, expect: { ok: false, error: 'UNAUTHORIZED' } },
      { call: 'putBlob', args: ['$stranger', { $ref: 'blobs.bHash' }, { $ref: 'blobs.b' }], now: T0, expect: { ok: false, error: 'UNAUTHORIZED' } },
      { call: 'setBlobQuota', args: [80], now: T0, expect: { ok: true } },
      { call: 'putBlob', args: ['$phone1', { $ref: 'blobs.bHash' }, { $ref: 'blobs.b' }], now: T0, expect: { ok: false, error: 'STORAGE_FULL' } },
      { call: 'setBlobQuota', args: [1000], now: T0, expect: { ok: true } },
      { call: 'putBlob', args: ['$phone1', { $ref: 'blobs.bHash' }, { $ref: 'blobs.b' }], now: T0, expect: { ok: true, stored: true } },
      { call: 'getBlob', args: ['$phone1', { $ref: 'blobs.aHash' }], now: T0, expect: { ok: true, bytes: fixtures.blobs.a } },
      { call: 'getBlob', args: ['$recovery', { $ref: 'blobs.aHash' }], now: T0, expect: { ok: false, error: 'UNAUTHORIZED' } },
      { call: 'listBlobs', args: ['$desktop', '', 1000], now: T0, expect: { ok: true, blobs: listed, more: false } },
      { call: 'listBlobs', args: ['$desktop', '', 1], now: T0, expect: { ok: true, blobs: [listed[0]], more: true } },
      { call: 'listBlobs', args: ['$desktop', listed[0].hash, 1], now: T0, expect: { ok: true, blobs: [listed[1]], more: false } },
      { call: 'listBlobs', args: ['$desktop', listed[1].hash, 1000], now: T0, expect: { ok: true, blobs: [], more: false } },
      { call: 'listBlobs', args: ['$desktop', 'NOT-A-HASH', 1000], now: T0, expect: { ok: false, error: 'BAD_REQUEST' } },
      { call: 'listBlobs', args: ['$desktop', '', 0], now: T0, expect: { ok: false, error: 'BAD_REQUEST' } },
      { call: 'listBlobs', args: ['$desktop', '', 1001], now: T0, expect: { ok: false, error: 'BAD_REQUEST' } },
      { call: 'listBlobs', args: ['$recovery', '', 1000], now: T0, expect: { ok: false, error: 'UNAUTHORIZED' } },
      { call: 'deleteBlob', args: ['$desktop', { $ref: 'blobs.aHash' }], now: T0, expect: { ok: true, deleted: true } },
      { call: 'deleteBlob', args: ['$desktop', { $ref: 'blobs.aHash' }], now: T0, expect: { ok: true, deleted: false } },
      { call: 'getBlob', args: ['$phone1', { $ref: 'blobs.aHash' }], now: T0, expect: { ok: false, error: 'NOT_FOUND' } },
      { call: 'appendMember', args: [{ $ref: 'r.revokeAfterPhone1' }], now: T0, expect: { ok: true, seq: 4, epoch: 2 } },
      { call: 'getBlob', args: ['$phone1', { $ref: 'blobs.bHash' }], now: T0, expect: { ok: false, error: 'DEVICE_REVOKED' } },
      { call: 'pull', args: ['$desktop', 3, 10], now: T0, expect: { ok: true, head: 4, entries: [[4, 'member']] } },
    ],
  });
  scenarios.push({
    name: 'revocation-and-epochs',
    description: 'Revoking a device starts a new key epoch (SYNC-4). The revoked device can neither append nor pull; an old-epoch append is refused with the current epoch; a retry the Hub already holds still gets its receipt.',
    steps: [...bring,
      { call: 'append', args: [{ $ref: 'e.d1' }], now: T0, expect: { ok: true, seq: 4 } },
      { call: 'append', args: [{ $ref: 'e.d2' }], now: T0, expect: { ok: true, seq: 5 } },
      { call: 'append', args: [{ $ref: 'e.p1' }], now: T0, expect: { ok: true, seq: 6 } },
      { call: 'appendMember', args: [{ $ref: 'r.revokeAfterPhone1' }], now: T0, expect: { ok: true, seq: 7, epoch: 2 } },
      { call: 'append', args: [{ $ref: 'e.p2' }], now: T0, expect: { ok: false, error: 'DEVICE_REVOKED' } },
      { call: 'pull', args: ['$phone1', 0, 10], now: T0, expect: { ok: false, error: 'DEVICE_REVOKED' } },
      { call: 'bootstrap', args: ['$phone1'], now: T0, expect: { ok: false, error: 'DEVICE_REVOKED' } },
      { call: 'append', args: [{ $ref: 'e.d1' }], now: T0, expect: { ok: true, seq: 4, duplicate: true } },
      { call: 'append', args: [{ $ref: 'e.d3' }], now: T0, expect: { ok: false, error: 'EPOCH_STALE', epoch: 2 } },
      { call: 'append', args: [{ $ref: 'e.d3e2' }], now: T0, expect: { ok: true, seq: 8, duplicate: false } },
      { call: 'bootstrap', args: ['$desktop'], now: T0, expect: { ok: true, epoch: 2, head: 8, wrapEpochs: [2], snapshotUpTo: null } },
    ],
  });
  scenarios.push({
    name: 'new-phone-after-rotation',
    description: 'A device added after a rotation holds only the new epoch\'s key, so it cannot read what earlier epochs sealed. Adding it therefore needs a snapshot of the current epoch that covers the rotation (SNAPSHOT_REQUIRED otherwise); it starts from that snapshot and pulls only after snapshot.upTo. The flow at the end is the new phone\'s: bootstrap, unwrap, open the snapshot, apply the tail, and reach the same state as a full replay.',
    steps: [...bring,
      { call: 'append', args: [{ $ref: 'e.d1' }], now: T0, expect: { ok: true, seq: 4 } },
      { call: 'append', args: [{ $ref: 'e.d2' }], now: T0, expect: { ok: true, seq: 5 } },
      { call: 'append', args: [{ $ref: 'e.p1' }], now: T0, expect: { ok: true, seq: 6 } },
      { call: 'appendMember', args: [{ $ref: 'r.revokeAfterPhone1' }], now: T0, expect: { ok: true, seq: 7, epoch: 2 } },
      { call: 'append', args: [{ $ref: 'e.d3e2' }], now: T0, expect: { ok: true, seq: 8 } },
      { call: 'appendMember', args: [{ $ref: 'r.addPhone2AfterRevoke' }], now: T0, expect: { ok: false, error: 'SNAPSHOT_REQUIRED' } },
      { call: 'putSnapshot', args: [{ $ref: 's.snapE2Early' }], now: T0, expect: { ok: false, error: 'BAD_REQUEST' } },
      { call: 'putSnapshot', args: [{ $ref: 's.snap8' }], now: T0, expect: { ok: false, error: 'EPOCH_STALE', epoch: 2 } },
      { call: 'putSnapshot', args: [{ $ref: 's.snapE2' }], now: T0, expect: { ok: true, stored: true } },
      { call: 'appendMember', args: [{ $ref: 'r.addPhone2AfterRevoke' }], now: T0, expect: { ok: true, seq: 9, epoch: 2 } },
      { call: 'append', args: [{ $ref: 'e.q1e2' }], now: T0, expect: { ok: true, seq: 10, duplicate: false } },
      { call: 'bootstrap', args: ['$phone2'], now: T0, expect: { ok: true, epoch: 2, head: 10, compactedThrough: 0, after: 8, membership: 5, wrapEpochs: [2], snapshotUpTo: 8 } },
      { call: 'pull', args: ['$phone2', 8, 100], now: T0, expect: { ok: true, head: 10, entries: [[9, 'member'], [10, 'op']] } },
    ],
    flows: [{ device: '$phone2', as: 'phone2', anchor: 'r.addPhone2AfterRevoke', readerVersion: 2, expect: { ok: true, cursor: 10, blocked: null, pending: 0, stateHash: '#after-rotation' } }],
  });
  scenarios.push({
    name: 'snapshot-checks',
    description: 'A snapshot is checked before it is stored: structure, author (an ordinary active member), signature, that it does not run past the journal, its key epoch, and that membershipIndex is the number of membership records at or before upTo (SPEC 8.4).',
    steps: [...bring, ...six,
      { call: 'putSnapshot', args: [{ $ref: 's.snapNoCounters' }], now: T0, expect: { ok: false, error: 'BAD_SNAPSHOT' } },
      { call: 'putSnapshot', args: [{ $ref: 's.snapUnknownDevice' }], now: T0, expect: { ok: false, error: 'BAD_SNAPSHOT' } },
      { call: 'putSnapshot', args: [{ $ref: 's.snapBadIndex' }], now: T0, expect: { ok: false, error: 'BAD_REQUEST' } },
      { call: 'putSnapshot', args: [{ $ref: 's.snapRecovery' }], now: T0, expect: { ok: false, error: 'UNAUTHORIZED' } },
      { call: 'putSnapshot', args: [{ $ref: 's.snapCountersHigh' }], now: T0, expect: { ok: false, error: 'BAD_SNAPSHOT' } },
      { call: 'putSnapshot', args: [{ $ref: 's.snapCountersMissing' }], now: T0, expect: { ok: false, error: 'BAD_SNAPSHOT' } },
      { call: 'appendMember', args: [{ $ref: 'r.addPhone2' }], now: T0, expect: { ok: true, seq: 10, epoch: 1 } },
      { call: 'putSnapshot', args: [{ $ref: 's.snapLateAuthor' }], now: T0, expect: { ok: false, error: 'UNAUTHORIZED' } },
      { call: 'putSnapshot', args: [{ $ref: 's.snap8' }], now: T0, expect: { ok: true, stored: true } },
      { call: 'putSnapshot', args: [{ $ref: 's.snap8' }], now: T0, expect: { ok: true, stored: false } },
    ],
  });
  scenarios.push({
    name: 'founder-rebootstraps-with-its-own-key',
    description: 'The founding desktop generated the epoch-1 vault key itself: no record wraps it. When it rejoins (a restart, a new Hub process) it supplies the key it persisted (`knownKeys`) and anchors on its own creation record; the epoch-2 key comes from the revocation\'s wraps. It reaches the state a full replay gives.',
    steps: [...bring,
      { call: 'append', args: [{ $ref: 'e.d1' }], now: T0, expect: { ok: true, seq: 4 } },
      { call: 'append', args: [{ $ref: 'e.d2' }], now: T0, expect: { ok: true, seq: 5 } },
      { call: 'append', args: [{ $ref: 'e.p1' }], now: T0, expect: { ok: true, seq: 6 } },
      { call: 'appendMember', args: [{ $ref: 'r.revokeAfterPhone1' }], now: T0, expect: { ok: true, seq: 7, epoch: 2 } },
      { call: 'append', args: [{ $ref: 'e.d3e2' }], now: T0, expect: { ok: true, seq: 8 } },
    ],
    flows: [{ device: '$desktop', as: 'desktop', anchor: 'r.create', knownKeys: { 1: 'K1' }, readerVersion: 2, expect: { ok: true, cursor: 8, blocked: null, stateHash: '#after-rotation-no-q' } }],
  });
  scenarios.push({
    name: 'membership-appended-during-bootstrap',
    description: 'A bootstrap answer is a point-in-time copy. A device is added after it was made; the next pull carries that membership entry. The joining device verifies the record against the chain head instead of blocking on a valid extension.',
    steps: [...bring,
      { call: 'append', args: [{ $ref: 'e.d1' }], now: T0, expect: { ok: true, seq: 4 } },
      { call: 'appendMember', args: [{ $ref: 'r.addPhone2' }], now: T0, expect: { ok: true, seq: 5, epoch: 1 } },
    ],
    flows: [{ device: '$phone1', as: 'phone1', anchor: 'r.addPhone1', fault: 'lateMember', readerVersion: 2, expect: { ok: true, cursor: 5, blocked: null, stateHash: '#d1' } }],
  });
  scenarios.push({
    name: 'invalid-command-is-consumed',
    description: 'A command that decrypts and authenticates but is not a valid command (the Hub cannot tell) is consumed like any invalid command (SPEC 6.4): its seq is used, nothing is applied, INVALID_COMMAND is noted, and the commands after it still apply. One buggy writer cannot strand the vault.',
    steps: [...bring,
      ...['d1', 'd2', 'd3Invalid', 'd4'].map((n, i) => ({ call: 'append', args: [{ $ref: `e.${n}` }], now: T0, expect: { ok: true, seq: 4 + i } })),
    ],
    flows: [{ device: '$phone1', as: 'phone1', anchor: 'r.addPhone1', readerVersion: 2, expect: { ok: true, cursor: 7, blocked: null, conflicts: ['INVALID_COMMAND'], stateHash: '#d1-d2-d4' } }],
  });
  scenarios.push({
    name: 'client-verifies-what-the-hub-says',
    description: 'A joining device does not trust the Hub: a damaged signature in the chain, in the snapshot or on a journal op each stops it (the chain and snapshot fail the bootstrap, a bad op blocks the replica at that entry), and the Hub\'s own `wraps` field is never used.',
    steps: [...bring, ...six,
      { call: 'putSnapshot', args: [{ $ref: 's.snap8' }], now: T0, expect: { ok: true, stored: true } },
    ],
    flows: [
      { device: '$phone1', as: 'phone1', anchor: 'r.addPhone1', fault: 'chain', readerVersion: 2, expect: { ok: false, error: 'BAD_SIGNATURE' } },
      { device: '$phone1', as: 'phone1', anchor: 'r.addPhone1', fault: 'snapshotSignature', readerVersion: 2, expect: { ok: false, error: 'BAD_SIGNATURE' } },
      { device: '$phone1', as: 'phone1', anchor: 'r.addPhone1', fault: 'opSignature', readerVersion: 2, expect: { ok: true, cursor: 8, blocked: { seq: 9, code: 'BAD_SIGNATURE' }, stateHash: '#d1-d5' } },
      { device: '$phone1', as: 'phone1', anchor: 'r.addPhone2', readerVersion: 2, expect: { ok: false, error: 'BAD_MEMBERSHIP' } },
    ],
  });
  scenarios.push({
    name: 'snapshot-carries-the-reader-floor',
    description: 'A snapshot is signed with the highest minReaderVersion of any command folded into it. A v2 reader that bootstraps from such a snapshot starts after upTo and would never meet the command that should have stopped it, so it refuses the snapshot (UPDATE_REQUIRED); a v3 reader installs it.',
    steps: [...bring,
      ...['d1', 'd2', 'd3'].map((n, i) => ({ call: 'append', args: [{ $ref: `e.${n}` }], now: T0, expect: { ok: true, seq: 4 + i } })),
      { call: 'append', args: [{ $ref: 'e.d4Future' }], now: T0, expect: { ok: true, seq: 7 } },
      { call: 'putSnapshot', args: [{ $ref: 's.snapFutureLow' }], now: T0, expect: { ok: false, error: 'BAD_SNAPSHOT' } },
      { call: 'putSnapshot', args: [{ $ref: 's.snapFuture' }], now: T0, expect: { ok: true, stored: true } },
      { call: 'ack', args: ['$desktop', 7], now: T0, expect: { ok: true } },
      { call: 'ack', args: ['$phone1', 7], now: T0, expect: { ok: true } },
      { call: 'compact', args: [], now: T0, expect: { ok: true, compactedThrough: 7 } },
    ],
    flows: [
      { device: '$phone1', as: 'phone1', anchor: 'r.addPhone1', readerVersion: 2, expect: { ok: false, error: 'UPDATE_REQUIRED' } },
      { device: '$phone1', as: 'phone1', anchor: 'r.addPhone1', readerVersion: 3, expect: { ok: true, cursor: 7, blocked: null, readerFloor: 3, stateHash: '#d1-d4' } },
    ],
  });
  scenarios.push({
    name: 'snapshots-and-compaction',
    description: 'Snapshots bound what the Hub keeps. Compaction goes only as far as the snapshot and as far as every active device has acknowledged; sequence numbers are never reused; a retry of a compacted command answers seq 0 (already inside a snapshot); a cursor behind the compaction must re-bootstrap (SYNC-2, SYNC-3).',
    steps: [...bring, ...six,
      { call: 'append', args: [{ $ref: 'e.p1' }], now: T0, expect: { ok: true, seq: 10 } },
      { call: 'append', args: [{ $ref: 'e.p2' }], now: T0, expect: { ok: true, seq: 11 } },
      { call: 'putSnapshot', args: [{ $ref: 's.snap8Tampered' }], now: T0, expect: { ok: false, error: 'BAD_SIGNATURE' } },
      { call: 'putSnapshot', args: [{ $ref: 's.snapBeyond' }], now: T0, expect: { ok: false, error: 'BAD_REQUEST' } },
      { call: 'putSnapshot', args: [{ $ref: 's.snapStranger' }], now: T0, expect: { ok: false, error: 'UNAUTHORIZED' } },
      { call: 'putSnapshot', args: [{ $ref: 's.snapEpoch2' }], now: T0, expect: { ok: false, error: 'EPOCH_STALE', epoch: 1 } },
      { call: 'compact', args: [], now: T0, expect: { ok: true, compactedThrough: 0 } },
      { call: 'putSnapshot', args: [{ $ref: 's.snap8' }], now: T0, expect: { ok: true, stored: true } },
      { call: 'putSnapshot', args: [{ $ref: 's.snap6' }], now: T0, expect: { ok: true, stored: false } },
      { call: 'ack', args: ['$desktop', 11], now: T0, expect: { ok: true, acked: 11 } },
      { call: 'ack', args: ['$phone1', 5], now: T0, expect: { ok: true, acked: 5 } },
      { call: 'compact', args: [], now: T0, expect: { ok: true, compactedThrough: 5, stale: [] } },
      { call: 'pull', args: ['$phone1', 3, 100], now: T0, expect: { ok: false, error: 'STALE_CURSOR', compactedThrough: 5 } },
      { call: 'pull', args: ['$phone1', 5, 100], now: T0, expect: { ok: true, head: 11, compactedThrough: 5, entries: [[6, 'op'], [7, 'op'], [8, 'op'], [9, 'op'], [10, 'op'], [11, 'op']] } },
      { call: 'append', args: [{ $ref: 'e.d1' }], now: T0, expect: { ok: true, seq: 0, duplicate: true } },
      { call: 'append', args: [{ $ref: 'e.d6' }], now: T0, expect: { ok: true, seq: 9, duplicate: true } },
      { call: 'append', args: [{ $ref: 'e.d7' }], now: T0, expect: { ok: true, seq: 12, duplicate: false } },
      { call: 'ack', args: ['$phone1', 11], now: T0, expect: { ok: true, acked: 11 } },
      { call: 'compact', args: [], now: T0, expect: { ok: true, compactedThrough: 8 } },
      { call: 'pull', args: ['$desktop', 7, 100], now: T0, expect: { ok: false, error: 'STALE_CURSOR', compactedThrough: 8 } },
      { call: 'pull', args: ['$desktop', 8, 100], now: T0, expect: { ok: true, head: 12, entries: [[9, 'op'], [10, 'op'], [11, 'op'], [12, 'op']] } },
      { call: 'bootstrap', args: ['$phone1'], now: T0, expect: { ok: true, epoch: 1, head: 12, compactedThrough: 8, after: 8, membership: 3, wrapEpochs: [1], snapshotUpTo: 8 } },
    ],
  });
  scenarios.push({
    name: 'partial-compaction-bootstrap',
    description: 'compactedThrough can be below snapshot.upTo while a live device\'s acknowledgement lags. A device that bootstraps starts from the snapshot, so its tail begins after snapshot.upTo (the `after` of the bootstrap), not after compactedThrough: the entries in between are already inside the state it installed.',
    steps: [...bring, ...six,
      { call: 'putSnapshot', args: [{ $ref: 's.snap8' }], now: T0, expect: { ok: true, stored: true } },
      { call: 'ack', args: ['$desktop', 9], now: T0, expect: { ok: true } },
      { call: 'ack', args: ['$phone1', 5], now: T0, expect: { ok: true } },
      { call: 'compact', args: [], now: T0, expect: { ok: true, compactedThrough: 5 } },
      { call: 'bootstrap', args: ['$phone1'], now: T0, expect: { ok: true, head: 9, compactedThrough: 5, after: 8, snapshotUpTo: 8 } },
      { call: 'pull', args: ['$phone1', 8, 100], now: T0, expect: { ok: true, entries: [[9, 'op']] } },
    ],
    flows: [{ device: '$phone1', as: 'phone1', anchor: 'r.addPhone1', readerVersion: 2, expect: { ok: true, cursor: 9, blocked: null, stateHash: '#d1-d6' } }],
  });
  scenarios.push({
    name: 'offline-phone-queue',
    description: 'A phone that queued three commands offline (deviceSeq 1..3) while the desktop moved on: it sends them in order when the desktop is reachable and gets seq numbers after the desktop\'s; a response lost in transit makes it resend the same bytes and get the same receipt; a command that skips a counter is refused (SYNC-2).',
    steps: [...bring,
      { call: 'append', args: [{ $ref: 'e.d1' }], now: T0, expect: { ok: true, seq: 4 } },
      { call: 'append', args: [{ $ref: 'e.d2' }], now: T0, expect: { ok: true, seq: 5 } },
      { call: 'append', args: [{ $ref: 'e.d3' }], now: T0, expect: { ok: true, seq: 6 } },
      { call: 'append', args: [{ $ref: 'e.p3' }], now: T0 + 1000, expect: { ok: false, error: 'DEVICE_SEQ_GAP', expected: 1 } },
      { call: 'append', args: [{ $ref: 'e.p1' }], now: T0 + 2000, expect: { ok: true, seq: 7, duplicate: false } },
      { call: 'append', args: [{ $ref: 'e.p2' }], now: T0 + 2000, expect: { ok: true, seq: 8, duplicate: false } },
      { call: 'append', args: [{ $ref: 'e.p2' }], now: T0 + 3000, expect: { ok: true, seq: 8, duplicate: true } },
      { call: 'append', args: [{ $ref: 'e.p3' }], now: T0 + 3000, expect: { ok: true, seq: 9, duplicate: false } },
      { call: 'pull', args: ['$phone1', 3, 100], now: T0 + 3000, expect: { ok: true, head: 9, entries: [[4, 'op'], [5, 'op'], [6, 'op'], [7, 'op'], [8, 'op'], [9, 'op']] } },
    ],
  });
  scenarios.push({
    name: 'dormant-device',
    description: 'A device not heard from for 90 days stops holding compaction back; when it returns its cursor is behind the compaction and it must re-bootstrap from the snapshot.',
    steps: [...bring, ...six,
      { call: 'putSnapshot', args: [{ $ref: 's.snap8' }], now: T0, expect: { ok: true, stored: true } },
      { call: 'ack', args: ['$phone1', 5], now: T0, expect: { ok: true } },
      { call: 'ack', args: ['$desktop', 9], now: T0 + 91 * DAY, expect: { ok: true, acked: 9 } },
      { call: 'compact', args: [], now: T0 + 91 * DAY, expect: { ok: true, compactedThrough: 8, stale: ['$phone1'] } },
      { call: 'pull', args: ['$phone1', 5, 10], now: T0 + 92 * DAY, expect: { ok: false, error: 'STALE_CURSOR', compactedThrough: 8 } },
      { call: 'bootstrap', args: ['$phone1'], now: T0 + 92 * DAY, expect: { ok: true, snapshotUpTo: 8, compactedThrough: 8, after: 8 } },
    ],
  });
  scenarios.push({
    name: 'seed-a-new-hub',
    description: 'A client can start a new Hub from a checkpoint: the membership chain AS OF the snapshot (its length is snapshot.membershipIndex, its epoch is snapshot.keyEpoch) and a snapshot written by an ordinary member of it (ARCH-EXIT). Everything is checked before anything is stored; refusals leave the Hub empty. The new journal continues after the snapshot, device counters continue where the snapshot says, and nothing behind the snapshot is served.',
    steps: [
      { call: 'seed', args: [{ membership: { $ref: 'chain3' }, snapshot: { $ref: 's.snap8Tampered' } }], now: T0, expect: { ok: false, error: 'BAD_SIGNATURE' } },
      { call: 'seed', args: [{ membership: { $ref: 'chain3' }, snapshot: { $ref: 's.snapNoCounters' } }], now: T0, expect: { ok: false, error: 'BAD_SNAPSHOT' } },
      { call: 'seed', args: [{ membership: { $ref: 'chain3' }, snapshot: { $ref: 's.snapRecovery' } }], now: T0, expect: { ok: false, error: 'UNAUTHORIZED' } },
      { call: 'seed', args: [{ membership: { $ref: 'chain3' }, snapshot: { $ref: 's.snapUnknownDevice' } }], now: T0, expect: { ok: false, error: 'BAD_SNAPSHOT' } },
      { call: 'seed', args: [{ membership: { $ref: 'chain4' }, snapshot: { $ref: 's.snap8' } }], now: T0, expect: { ok: false, error: 'BAD_REQUEST' } },
      { call: 'seed', args: [{ membership: { $ref: 'chain3' }, snapshot: { $ref: 's.snap8' } }], now: T0, expect: { ok: true, head: 8, epoch: 1 } },
      { call: 'seed', args: [{ membership: { $ref: 'chain3' }, snapshot: { $ref: 's.snap8' } }], now: T0, expect: { ok: false, error: 'BAD_MEMBERSHIP' } },
      { call: 'append', args: [{ $ref: 'e.d5' }], now: T0, expect: { ok: true, seq: 0, duplicate: true } },
      { call: 'append', args: [{ $ref: 'e.d7' }], now: T0, expect: { ok: false, error: 'DEVICE_SEQ_GAP', expected: 6 } },
      { call: 'append', args: [{ $ref: 'e.d6' }], now: T0, expect: { ok: true, seq: 9, duplicate: false } },
      { call: 'append', args: [{ $ref: 'e.p1' }], now: T0, expect: { ok: true, seq: 10, duplicate: false } },
      { call: 'pull', args: ['$phone1', 0, 10], now: T0, expect: { ok: false, error: 'STALE_CURSOR', compactedThrough: 8 } },
      { call: 'pull', args: ['$phone1', 8, 10], now: T0, expect: { ok: true, head: 10, entries: [[9, 'op'], [10, 'op']] } },
      { call: 'bootstrap', args: ['$phone1'], now: T0, expect: { ok: true, epoch: 1, head: 10, compactedThrough: 8, after: 8, membership: 3, wrapEpochs: [1], snapshotUpTo: 8 } },
    ],
  });
  scenarios.push({
    name: 'restore-from-kit',
    description: 'Every device is lost. The Recovery Kit and a backup bundle (chain up to the snapshot, snapshot) seed a new Hub; the recovery key signs the record that adds the replacement device; that device bootstraps from the snapshot and reaches the state the snapshot holds (SPEC 11). The recovery key itself still cannot write the journal.',
    steps: [
      { call: 'seed', args: [{ membership: { $ref: 'chain3' }, snapshot: { $ref: 's.snap8' } }], now: T0, expect: { ok: true, head: 8, epoch: 1 } },
      { call: 'append', args: [{ $ref: 'e.recovery1' }], now: T0, expect: { ok: false, error: 'UNAUTHORIZED' } },
      { call: 'appendMember', args: [{ $ref: 'r.restorePhone2' }], now: T0, expect: { ok: true, seq: 9, epoch: 1 } },
      { call: 'bootstrap', args: ['$phone2'], now: T0, expect: { ok: true, epoch: 1, head: 9, compactedThrough: 8, after: 8, membership: 4, wrapEpochs: [1], snapshotUpTo: 8 } },
      { call: 'pull', args: ['$phone2', 8, 10], now: T0, expect: { ok: true, entries: [[9, 'member']] } },
    ],
    flows: [{ device: '$phone2', as: 'phone2', anchor: 'r.restorePhone2', readerVersion: 2, expect: { ok: true, cursor: 9, blocked: null, stateHash: '#d1-d5' } }],
  });

  // Device ids written as "$name" in steps are replaced by the real ids so the vectors read well.
  const names = Object.fromEntries(Object.entries(k).map(([n, x]) => [`$${n}`, x.device]));
  const subst = (v) => (typeof v === 'string' && names[v] ? names[v] : Array.isArray(v) ? v.map(subst) : v && typeof v === 'object' && !v.$ref ? Object.fromEntries(Object.entries(v).map(([a, b]) => [a, subst(b)])) : v);
  for (const sc of scenarios) sc.steps = sc.steps.map((st) => ({ ...st, args: subst(st.args), expect: subst(st.expect) }));

  // State hashes the flows must reach: a full replay of the named commands, independent of any snapshot.
  const replay = (list) => { const st = newState(); for (const x of list) applyCommand(st, x.command, { seq: x.seq, device: x.device }); return stateHash(st); };
  const D = k.desktop.device;
  const hashes = {
    '#d1': replay(c.d.slice(0, 1).map((cm, i) => ({ command: cm, seq: 4 + i, device: D }))),
    '#after-rotation-no-q': replay(afterRotation),
    '#d1-d3': replay(c.d.slice(0, 3).map((cm, i) => ({ command: cm, seq: 4 + i, device: D }))),
    '#d1-d2-d4': replay([0, 1, 3].map((i) => ({ command: c.d[i], seq: 4 + (i === 3 ? 3 : i), device: D }))),
    '#d1-d4': replay(c.d.slice(0, 4).map((cm, i) => ({ command: cm, seq: 4 + i, device: D }))),
    '#d1-d5': replay(c.d.slice(0, 5).map((cm, i) => ({ command: cm, seq: 4 + i, device: D }))),
    '#d1-d6': replay(c.d.slice(0, 6).map((cm, i) => ({ command: cm, seq: 4 + i, device: D }))),
    '#after-rotation': replay([...afterRotation, { command: cmd('q-1', [pin('pin-q1', 'home', 'https://example.com/q1', 'Phone 2')]), seq: 10, device: k.phone2.device }]),
  };
  const secretKeys = Object.fromEntries(Object.entries(k).map(([n, x]) => [n, { privateKey: hexOf(x.privateKey), publicKey: hexOf(x.publicKey), device: x.device }]));
  const recordRefs = { 'r.create': r.create, 'r.addPhone1': r.addPhone1, 'r.addPhone2': r.addPhone2, 'r.addPhone2AfterRevoke': r.addPhone2AfterRevoke, 'r.restorePhone2': r.restorePhone2 };
  for (const sc of scenarios) for (const f of sc.flows ?? []) {
    f.device = names[f.device];
    f.expect = { ...f.expect, ...(f.expect.stateHash ? { stateHash: hashes[f.expect.stateHash] } : {}) };
    const rec = recordRefs[f.anchor];
    f.anchor = { record: f.anchor, index: rec.index, hash: recordHash(rec) };
    if (f.knownKeys) f.knownKeys = Object.fromEntries(Object.entries(f.knownKeys).map(([e, name]) => [e, hexOf(w.K[Number(e)])]));
  }

  for (const sc of scenarios) {
    const h = new RefHub();
    const problems = runScenario(h, fixtures, sc.steps);
    if (problems.length) throw new Error(`hub vector ${sc.name} disagrees with the reference Hub:\n${problems.join('\n')}`);
    for (const f of sc.flows ?? []) {
      const who = { device: f.device, privateKey: Buffer.from(secretKeys[f.as].privateKey, 'hex'), publicKey: Buffer.from(secretKeys[f.as].publicKey, 'hex') };
      const knownKeys = new Map(Object.entries(f.knownKeys ?? {}).map(([e, hx]) => [Number(e), Buffer.from(hx, 'hex')]));
      const got = bootstrapClient(f.fault ? faultyHub(h, f.fault) : h, who, { readerVersion: f.readerVersion, anchor: { index: f.anchor.index, hash: f.anchor.hash }, knownKeys });
      for (const [field, value] of Object.entries(f.expect)) if (JSON.stringify(got[field]) !== JSON.stringify(value)) throw new Error(`hub vector ${sc.name}: flow of ${f.as}: ${field} is ${JSON.stringify(got[field])}, expected ${JSON.stringify(value)}`);
    }
  }
  return {
    description: 'Hub journal vectors (SPEC section 8). Each scenario starts with an empty Hub and runs `steps` in order; a step is { call, args, now, expect } where "$ref" arguments name fixtures. `expect` is a subset match against the summarized result (see packages/protocol/src/hubdriver.mjs): pull lists [seq, kind], bootstrap lists counts. Times are milliseconds. After the steps, each entry of `flows` is a device joining through bootstrapClient (bootstrap, unwrap the keys it was given, open the snapshot, pull the tail after `after`, apply): the replica it ends with must have `expect` (cursor, blocked, state hash). `secretKeys` are TEST keys so a flow can run.',
    keys: Object.fromEntries(Object.entries(k).map(([n, x]) => [n, x.device])),
    secretKeys, vaultKeys: { 1: hexOf(w.K[1]), 2: hexOf(w.K[2]) }, fixtures, scenarios,
  };
}
