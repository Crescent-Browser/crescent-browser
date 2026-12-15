// Copyright 2026 Crescent Authors. MIT License.
// Vectors for SPEC 8.9 (the Hub move): the hub.move record and its checks, and a Hub that freezes and is seeded from a checkpoint.
import { b64 } from '../../src/b64.mjs';
import { recordHash, ZERO_HASH } from '../../src/membership.mjs';
import { makeHubMove, hubMoveHash, hubMoveSigningBytes, verifyHubMoves } from '../../src/hubmove.mjs';
import { sign } from '../../src/crypto.mjs';
import { RefHub } from '../../src/refhub.mjs';
import { applyCommand, newState, stateHash } from '../../src/model.mjs';
import { bootstrapClient, runScenario } from '../../src/hubdriver.mjs';
import { VAULT, hexOf } from './fixtures.mjs';
import { commands, seal, snapshotOf, world } from './world.mjs';

const T0 = 1_800_000_000_000;

export function hubMove() {
  const w = world();
  const c = commands();
  const { k } = w;
  const base = [w.create, w.addRecovery, w.addPhone1, w.addPhone2];       // desktop, recovery, phone1, phone2: the Hub moves between the desktop (A) and phone1 (B)
  const revoked = [...base, w.revokePhone1];                                // phone1 revoked afterwards
  const head = recordHash(base[3]);
  const make = (key, to, index, prev, extra = {}) => makeHubMove({ key, vault: VAULT, index, prev, toPublicKey: to.publicKey, membershipIndex: 4, membershipHead: head, upTo: 7 + index, epoch: 1, moveId: `00000000-0000-4000-8000-0000000000${String(index).padStart(2, '0')}`, ...extra });
  const m1 = make(k.desktop, k.phone1, 1, ZERO_HASH);
  const m2 = make(k.phone1, k.desktop, 2, hubMoveHash(m1));
  const m3 = make(k.desktop, k.phone1, 3, hubMoveHash(m2));
  const resign = (r, key, patch = {}) => { const x = { ...r, ...patch, signature: '' }; return { ...x, signature: b64(sign(key.privateKey, key.publicKey, hubMoveSigningBytes(x))) }; };
  const none = { index: 0, hash: ZERO_HASH };
  const pubOf = (name) => b64(k[name].publicKey);

  const valid = [
    { name: 'the first move', pinned: 'desktop', last: none, moves: [m1], expect: { ok: true, index: 1, to: 'phone1', upTo: 8 } },
    { name: 'a device that never followed meets three moves (there and back and there)', pinned: 'desktop', last: none, moves: [m1, m2, m3], expect: { ok: true, index: 3, to: 'phone1', upTo: 10 } },
    { name: 'a device pinned to the second Hub ignores the record before', pinned: 'phone1', last: { index: 1, hash: hubMoveHash(m1) }, moves: [m1, m2, m3], expect: { ok: true, index: 3, to: 'phone1', upTo: 10 } },
    { name: 'the move back', pinned: 'phone1', last: { index: 1, hash: hubMoveHash(m1) }, moves: [m1, m2], expect: { ok: true, index: 2, to: 'desktop', upTo: 9 } },
  ].map((x) => ({ ...x, membership: 'base' }));
  const bad = (name, pinned, moves, error, extra = {}) => ({ name, pinned, last: none, moves, membership: 'base', expect: { ok: false, error }, ...extra });
  const invalid = [
    bad('signed by a device that is not the Hub being left', 'desktop', [resign(m1, k.phone2, { signer: k.phone2.device })], 'BAD_HUB_MOVE'),
    bad('signed by the right device id but another key', 'desktop', [resign(m1, k.phone2)], 'BAD_HUB_MOVE'),
    bad('signed by the Recovery Kit key (a planned move is signed by the Hub being left)', 'desktop', [resign(m1, k.recovery, { signer: k.recovery.device })], 'BAD_HUB_MOVE'),
    bad('no record starts at the pinned key', 'phone2', [m1, m2], 'NOT_THIS_HUB'),
    bad('a gap in index', 'desktop', [m1, make(k.phone1, k.desktop, 3, hubMoveHash(m1))], 'BAD_HUB_MOVE'),
    bad('prev is not the hash of the record before', 'desktop', [m1, make(k.phone1, k.desktop, 2, ZERO_HASH)], 'BAD_HUB_MOVE'),
    bad('the first record of a vault must have no previous record', 'desktop', [make(k.desktop, k.phone1, 1, hubMoveHash(m3))], 'BAD_HUB_MOVE'),
    bad('the second record starts at a Hub the first did not hand over to', 'desktop', [m1, make(k.desktop, k.phone1, 2, hubMoveHash(m1))], 'BAD_HUB_MOVE'),
    { name: 'the new Hub was revoked later', pinned: 'desktop', last: none, moves: [m1], membership: 'revoked', expect: { ok: false, error: 'HUB_REVOKED' } },
    bad('the new Hub is the Recovery Kit key (role recovery)', 'desktop', [make(k.desktop, k.recovery, 1, ZERO_HASH)], 'BAD_HUB_MOVE'),
    bad('membershipHead is not the chain record at membershipIndex', 'desktop', [make(k.desktop, k.phone1, 1, ZERO_HASH, { membershipHead: recordHash(base[2]) })], 'BAD_HUB_MOVE'),
    bad('membershipIndex is beyond the chain', 'desktop', [make(k.desktop, k.phone1, 1, ZERO_HASH, { membershipIndex: 5 })], 'BAD_HUB_MOVE'),
    bad('the signer was not a member yet at membershipIndex', 'phone1', [make(k.phone1, k.desktop, 2, hubMoveHash(m1), { membershipIndex: 2, membershipHead: recordHash(base[1]) })], 'BAD_HUB_MOVE', { last: { index: 1, hash: hubMoveHash(m1) } }),
    bad('a record of another vault', 'desktop', [resign(m1, k.desktop, { vault: 'AAAAAAAAAAAAAAAAAAAAAA' })], 'BAD_HUB_MOVE'),
    bad('toPublicKey is not the key of to', 'desktop', [resign(m1, k.desktop, { toPublicKey: pubOf('phone2') })], 'BAD_HUB_MOVE'),
    bad('an unknown field', 'desktop', [resign({ ...m1, extra: 1 }, k.desktop)], 'BAD_HUB_MOVE'),
    bad('a signature that is not one', 'desktop', [{ ...m1, signature: b64(Buffer.alloc(63)) }], 'BAD_HUB_MOVE'),
  ].map((x) => ({ ...x, membership: x.membership ?? 'base' }));
  const chains = { base, revoked };
  const run = (x) => verifyHubMoves({ membership: chains[x.membership], pinned: k[x.pinned].publicKey, last: x.last, moves: x.moves });
  for (const x of valid) {
    const r = run(x);
    if (!r.ok || r.index !== x.expect.index || r.to !== k[x.expect.to].device || r.upTo !== x.expect.upTo) throw new Error(`hub-move vector "${x.name}" disagrees with the reference: ${JSON.stringify(r)}`);
    x.expect = { ok: true, index: r.index, hash: r.hash, to: r.to, upTo: r.upTo, epoch: r.epoch, hubKey: b64(r.hubKey) };
  }
  for (const x of invalid) {
    const r = run(x);
    if (r.ok || r.error !== x.expect.error) throw new Error(`hub-move vector "${x.name}" disagrees with the reference: ${JSON.stringify(r)}`);
  }
  const named = (arr) => arr.map((x) => ({ ...x, pinned: k[x.pinned].device }));

  // ---- a Hub that freezes, and a Hub seeded from its checkpoint ----
  const fixtures = { r: { create: w.create, addRecovery: w.addRecovery, addPhone1: w.addPhone1, addPhone2: w.addPhone2 }, e: {}, s: {} };
  c.d.slice(0, 6).forEach((cm, i) => { fixtures.e[`d${i + 1}`] = seal(w, 'desktop', 1, i + 1, cm); });
  c.p.slice(0, 3).forEach((cm, i) => { fixtures.e[`p${i + 1}`] = seal(w, 'phone1', 1, i + 1, cm); });
  const D = k.desktop.device, P1 = k.phone1.device;
  const applied = [{ command: c.d[0], seq: 4, device: D }, { command: c.d[1], seq: 5, device: D }, { command: c.d[2], seq: 6, device: D }, { command: c.p[0], seq: 7, device: P1 }, { command: c.d[3], seq: 8, device: D }];
  fixtures.s.snap8 = snapshotOf(w, 'desktop', 8, 1, 3, { [D]: 4, [P1]: 1 }, applied, 'move-snap8');
  const bring = [
    { call: 'createVault', args: [{ $ref: 'r.create' }], now: T0, expect: { ok: true, seq: 1 } },
    { call: 'appendMember', args: [{ $ref: 'r.addRecovery' }], now: T0, expect: { ok: true, seq: 2 } },
    { call: 'appendMember', args: [{ $ref: 'r.addPhone1' }], now: T0, expect: { ok: true, seq: 3 } },
  ];
  const scenarios = [{
    name: 'frozen-hub',
    description: 'A Hub that is moving (SPEC 8.9) answers every write of another device UNAVAILABLE, a code every client retries with the same bytes; reads go on; the Hub\'s own device may still write (its outbox, its checkpoint). `freeze` and `unfreeze` are the host\'s calls, not protocol calls; `handover` is GET /v2/handover.',
    steps: [...bring,
      ...['d1', 'd2', 'd3'].map((n, i) => ({ call: 'append', args: [{ $ref: `e.${n}` }], now: T0, expect: { ok: true, seq: 4 + i, duplicate: false } })),
      { call: 'append', args: [{ $ref: 'e.p1' }], now: T0, expect: { ok: true, seq: 7, duplicate: false } },
      { call: 'freeze', args: ['$desktop'], now: T0, expect: { ok: true } },
      { call: 'append', args: [{ $ref: 'e.p2' }], now: T0, expect: { ok: false, error: 'UNAVAILABLE' } },
      { call: 'append', args: [{ $ref: 'e.p1' }], now: T0, expect: { ok: false, error: 'UNAVAILABLE' } },
      { call: 'appendMember', args: [{ $ref: 'r.addPhone2' }], now: T0, expect: { ok: false, error: 'UNAVAILABLE' } },
      { call: 'putBlob', args: ['$phone1', '0'.repeat(64), 'AA=='], now: T0, expect: { ok: false, error: 'UNAVAILABLE' } },
      { call: 'pull', args: ['$phone1', 6, 100], now: T0, expect: { ok: true, head: 7, entries: [[7, 'op']] } },
      { call: 'ack', args: ['$phone1', 7], now: T0, expect: { ok: true, acked: 7 } },
      { call: 'bootstrap', args: ['$phone1'], now: T0, expect: { ok: true, head: 7, membership: 3 } },
      { call: 'handover', args: ['$phone1'], now: T0, expect: { ok: true, moves: [] } },
      { call: 'append', args: [{ $ref: 'e.d4' }], now: T0, expect: { ok: true, seq: 8, duplicate: false } },
      { call: 'putSnapshot', args: [{ $ref: 's.snap8' }], now: T0, expect: { ok: true, stored: true } },
      { call: 'unfreeze', args: [], now: T0, expect: { ok: true } },
      { call: 'append', args: [{ $ref: 'e.p2' }], now: T0, expect: { ok: true, seq: 9, duplicate: false } },
    ],
  }, {
    name: 'seeded-after-move',
    description: 'The new Hub is seeded from the old Hub\'s checkpoint at its head (8.6). A command the old Hub took whose answer was lost comes again as a duplicate with no seq (8.2 step 5); a command queued during the freeze is the device\'s next one; a cursor below the checkpoint is stale and the device bootstraps from the snapshot.',
    steps: [
      { call: 'seed', args: [{ membership: [{ $ref: 'r.create' }, { $ref: 'r.addRecovery' }, { $ref: 'r.addPhone1' }], snapshot: { $ref: 's.snap8' } }], now: T0, expect: { ok: true, head: 8, epoch: 1 } },
      { call: 'append', args: [{ $ref: 'e.p1' }], now: T0, expect: { ok: true, seq: 0, duplicate: true } },
      { call: 'append', args: [{ $ref: 'e.d4' }], now: T0, expect: { ok: true, seq: 0, duplicate: true } },
      { call: 'append', args: [{ $ref: 'e.p3' }], now: T0, expect: { ok: false, error: 'DEVICE_SEQ_GAP', expected: 2 } },
      { call: 'append', args: [{ $ref: 'e.p2' }], now: T0, expect: { ok: true, seq: 9, duplicate: false } },
      { call: 'append', args: [{ $ref: 'e.d5' }], now: T0, expect: { ok: true, seq: 10, duplicate: false } },
      { call: 'append', args: [{ $ref: 'e.d5' }], now: T0, expect: { ok: true, seq: 10, duplicate: true } },
      { call: 'pull', args: ['$desktop', 3, 10], now: T0, expect: { ok: false, error: 'STALE_CURSOR', compactedThrough: 8 } },
      { call: 'pull', args: ['$desktop', 8, 10], now: T0, expect: { ok: true, head: 10, entries: [[9, 'op'], [10, 'op']] } },
      { call: 'bootstrap', args: ['$phone1'], now: T0, expect: { ok: true, head: 10, compactedThrough: 8, after: 8, membership: 3, snapshotUpTo: 8 } },
    ],
    flows: [{ device: '$phone1', as: 'phone1', anchor: 'r.addPhone1', readerVersion: 2, expect: { ok: true, cursor: 10, blocked: null, pending: 0, stateHash: '#d1-d5' } }],
  }];
  const names = Object.fromEntries(Object.entries(k).map(([n, x]) => [`$${n}`, x.device]));
  const subst = (v) => (typeof v === 'string' && names[v] ? names[v] : Array.isArray(v) ? v.map(subst) : v && typeof v === 'object' && !v.$ref ? Object.fromEntries(Object.entries(v).map(([a, b]) => [a, subst(b)])) : v);
  for (const sc of scenarios) sc.steps = sc.steps.map((st) => ({ ...st, args: subst(st.args), expect: subst(st.expect) }));
  const replay = (list) => { const st = newState(); for (const x of list) applyCommand(st, x.command, { seq: x.seq, device: x.device }); return stateHash(st); };
  const hashes = { '#d1-d5': replay([...applied, { command: c.p[1], seq: 9, device: P1 }, { command: c.d[4], seq: 10, device: D }]) };
  for (const sc of scenarios) for (const f of sc.flows ?? []) {
    f.device = names[f.device];
    f.expect = { ...f.expect, stateHash: hashes[f.expect.stateHash] };
    f.anchor = { record: f.anchor, index: 3, hash: recordHash(w.addPhone1) };
  }
  const secretKeys = Object.fromEntries(Object.entries(k).map(([n, x]) => [n, { privateKey: hexOf(x.privateKey), publicKey: hexOf(x.publicKey), device: x.device }]));
  for (const sc of scenarios) {
    const h = new RefHub();
    const problems = runScenario(h, fixtures, sc.steps);
    if (problems.length) throw new Error(`hub-move vector ${sc.name} disagrees with the reference Hub:\n${problems.join('\n')}`);
    for (const f of sc.flows ?? []) {
      const who = { device: f.device, privateKey: Buffer.from(secretKeys[f.as].privateKey, 'hex'), publicKey: Buffer.from(secretKeys[f.as].publicKey, 'hex') };
      const got = bootstrapClient(h, who, { readerVersion: f.readerVersion, anchor: { index: f.anchor.index, hash: f.anchor.hash } });
      for (const [field, value] of Object.entries(f.expect)) if (JSON.stringify(got[field]) !== JSON.stringify(value)) throw new Error(`hub-move vector ${sc.name}: flow of ${f.as}: ${field} is ${JSON.stringify(got[field])}, expected ${JSON.stringify(value)}`);
    }
  }
  return {
    description: 'Hub move vectors (SPEC 8.9). `moves`: the records of a Hub that went from the desktop to phone1 and back and there again. `valid` and `invalid` run verifyHubMoves: `membership` names a chain in `chains`, `pinned` is the device id of the key the checking device pinned, `last` the last record it accepted, `moves` the list the Hub offers; `expect` has the last accepted record\'s index, hash, `to`, `upTo` and `hubKey`, or the error. `scenarios` run like hub.json\'s, with the host calls `freeze` ([the Hub\'s own device id]) and `unfreeze`, and `handover`; the TypeScript Hub (packages/hub) has no freeze (it cannot be moved from or to in the first release) and does not run them. All keys are TEST keys.',
    keys: Object.fromEntries(Object.entries(k).map(([n, x]) => [n, x.device])),
    secretKeys, vault: VAULT,
    chains, moves: { m1, m2, m3 },
    valid: named(valid), invalid: named(invalid),
    fixtures, scenarios,
  };
}
