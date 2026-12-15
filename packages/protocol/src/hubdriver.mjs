// Copyright 2026 Crescent Authors. MIT License.
// Runs hub vectors against any Hub that offers the SPEC section 8 calls. A Hub under test is wrapped in an
// object with the same method names as RefHub returning { ok, ... } or { ok:false, error, ... }.
import { checkEnvelope, checkSnapshot, openCommand, openSnapshot, ProtocolError, verifyEnvelope, verifySnapshot } from './envelope.mjs';
import { applyRecord, recordHash, unwrapVaultKey, verifyChain, wrapFor } from './membership.mjs';
import { Replica, stateHash, validateSerializedState } from './model.mjs';

export const resolve = (fixtures, value) => {
  if (value && typeof value === 'object' && !Array.isArray(value)) {
    if (typeof value.$ref === 'string') return structuredClone(value.$ref.split('.').reduce((o, k) => o[k], fixtures));
    return Object.fromEntries(Object.entries(value).map(([k, v]) => [k, resolve(fixtures, v)]));
  }
  if (Array.isArray(value)) return value.map((v) => resolve(fixtures, v));
  return value;
};

// What a vector compares: a stable summary of each result (never bodies of envelopes).
export function summarize(call, r) {
  if (!r.ok) return r;
  if (call === 'pull') return { ok: true, head: r.head, compactedThrough: r.compactedThrough, entries: r.entries.map((e) => [e.seq, e.kind]) };
  if (call === 'bootstrap') return { ok: true, epoch: r.epoch, head: r.head, compactedThrough: r.compactedThrough, after: r.after, membership: r.membership.length, wrapEpochs: r.wraps.map((w) => w.epoch), snapshotUpTo: r.snapshot ? r.snapshot.upTo : null };
  return r;
}
export function matches(actual, expect) {
  if (Array.isArray(expect)) return Array.isArray(actual) && actual.length === expect.length && expect.every((e, i) => matches(actual[i], e));
  if (expect !== null && typeof expect === 'object') return actual !== null && typeof actual === 'object' && Object.entries(expect).every(([k, v]) => matches(actual[k], v));
  return actual === expect;
}
// steps: [{ call, args:[...], now?, expect }]. Returns the list of mismatches (empty when the Hub conforms).
export function runScenario(hub, fixtures, steps) {
  const problems = [];
  steps.forEach((step, i) => {
    const args = resolve(fixtures, step.args ?? []);
    const actual = summarize(step.call, hub[step.call](...args, step.now ?? 0));
    if (!matches(actual, step.expect)) problems.push(`step ${i} ${step.call}: expected ${JSON.stringify(step.expect)}, got ${JSON.stringify(actual)}`);
  });
  return problems;
}

// What a device does to join or rejoin (SPEC 8.5), verifying everything the Hub says rather than trusting it:
//  - `anchor` ({index, hash}) is REQUIRED: a record the device already trusts (its own join record from pairing or restore; the founder's own
//    creation record on the desktop). The chain must verify from its first record and contain it at that index; without an anchor a Hub could
//    hand over any self-consistent chain;
//  - the vault keys come from wraps inside verified records (plus `knownKeys`: keys the device itself persisted, e.g. the founder's epoch-1 key,
//    which no record wraps), never from the Hub's own `wraps` field;
//  - a snapshot is refused if it needs a newer reader, and must be signed by an ordinary member of the chain as of its checkpoint;
//  - every journal entry must carry an envelope (an opened command would skip every check) of THIS vault, sealed under the epoch current at that
//    point of the stream, signed by an ordinary member that was active there, and be that member's next deviceSeq; membership entries must extend
//    the verified chain (a record beyond the bootstrap copy, appended meanwhile, is verified against the chain head and its key installed).
// `who` is { device, privateKey, publicKey }. Returns { ok, cursor, blocked, stateHash, pending } of the resulting replica, or { ok:false, error }.
export function bootstrapClient(hub, who, { readerVersion = 2, anchor, knownKeys = new Map() } = {}) {
  if (!anchor) throw new Error('bootstrapClient needs the anchor: the membership record this device already trusts');
  const b = hub.bootstrap(who.device);
  if (!b.ok) return b;
  const fail = (error, message) => ({ ok: false, error, ...(message ? { message } : {}) });
  let chain;
  try { chain = verifyChain(b.membership); } catch (e) { return fail(e.code ?? 'BAD_MEMBERSHIP', e.message); }
  const vault = chain.vault;
  if (!b.membership[anchor.index - 1] || recordHash(b.membership[anchor.index - 1]) !== anchor.hash) return fail('BAD_MEMBERSHIP', 'the chain does not contain the trusted record');
  const records = b.membership.slice();
  const keys = new Map(knownKeys);
  const learn = () => {
    for (const r of records) {
      if ((r.type !== 'member.add' && r.type !== 'member.revoke') || keys.has(r.epoch)) continue;
      const wrap = wrapFor(records, who.device, r.epoch);
      if (wrap) keys.set(r.epoch, unwrapVaultKey({ vault, epoch: r.epoch, device: who.device, key: who, wrap }));
    }
  };
  try { learn(); } catch (e) { return fail(e.code ?? 'BAD_CIPHERTEXT', e.message); }
  const keyFor = (epoch) => { const k = keys.get(epoch); if (!k) throw new ProtocolError('BAD_CIPHERTEXT', `no key for epoch ${epoch}`); return k; };
  let snapshot = null;
  let k = 0;
  const counters = new Map();
  if (b.snapshot) {
    try { checkSnapshot(b.snapshot); } catch (e) { return fail(e.code ?? 'BAD_SNAPSHOT', e.message); }
    if (b.snapshot.minReaderVersion > readerVersion) return fail('UPDATE_REQUIRED', 'the snapshot needs a newer reader');
    // the checkpoint must lie inside the verified chain, in this vault, at the epoch the chain has there
    if (b.snapshot.vault !== vault || b.snapshot.membershipIndex > b.membership.length) return fail('BAD_SNAPSHOT', 'the snapshot does not match the verified chain');
    let at;
    try { at = verifyChain(b.membership.slice(0, b.snapshot.membershipIndex)); } catch (e) { return fail(e.code ?? 'BAD_MEMBERSHIP', e.message); }
    if (at.epoch !== b.snapshot.keyEpoch) return fail('BAD_SNAPSHOT', 'the snapshot epoch is not the chain epoch at its checkpoint');
    const author = at.members.get(b.snapshot.device);
    if (!author || !author.active || author.role !== 'member' || !verifySnapshot(b.snapshot, author.publicKey)) return fail('BAD_SIGNATURE', 'snapshot');
    try { snapshot = { upTo: b.snapshot.upTo, minReaderVersion: b.snapshot.minReaderVersion, state: openSnapshot({ vaultKey: keyFor(b.snapshot.keyEpoch), snapshot: b.snapshot }) }; validateSerializedState(snapshot.state); } catch (e) { return fail(e.code ?? 'BAD_CIPHERTEXT', e.message); }
    k = b.snapshot.membershipIndex;
    for (const [d, n] of Object.entries(b.snapshot.deviceSeqs)) counters.set(d, n);
  }
  let state = k ? verifyChain(b.membership.slice(0, k)) : null;
  const onMember = (record) => {
    if (k < records.length) {
      if (recordHash(record) !== recordHash(records[k])) throw new ProtocolError('BAD_MEMBERSHIP', 'a membership entry that is not the next record of the verified chain');
    } else {
      records.push(record); // appended after the bootstrap copy was made: verified against the chain head below, key learned from its wraps
    }
    try { state = applyRecord(state, record); } catch (e) { if (k >= records.length - 1 && records.length > b.membership.length) records.pop(); throw e; }
    k++;
    learn();
  };
  const open = (envelope) => {
    checkEnvelope(envelope); // the shape first: nothing below reads a field that is not there
    const m = state?.members.get(envelope.device);
    if (!m || !m.active || m.role !== 'member' || envelope.vault !== vault || envelope.keyEpoch !== state.epoch || envelope.deviceSeq !== (counters.get(envelope.device) ?? 0) + 1 ||
        !verifyEnvelope(envelope, m.publicKey)) throw new ProtocolError('BAD_SIGNATURE', 'an entry that is not the next command of an ordinary member of this vault in the current epoch');
    try {
      const command = openCommand({ vaultKey: keyFor(envelope.keyEpoch), envelope, readerVersion });
      counters.set(envelope.device, envelope.deviceSeq); // advanced only when the entry is consumed
      return command;
    } catch (e) {
      if (e && e.code === 'INVALID_COMMAND') counters.set(envelope.device, envelope.deviceSeq); // consumed too: it uses its seq and its counter
      throw e;
    }
  };
  const replica = new Replica(who.device, snapshot, { open, onMember });
  // a page may hold fewer entries than asked for (a response byte limit): continue until the journal head, and refuse a page that makes no progress
  for (;;) {
    const page = hub.pull(who.device, replica.cursor, 1000);
    if (!page.ok) return page;
    const before = replica.cursor;
    replica.remote(page.entries);
    if (replica.blocked || replica.cursor >= page.head) break;
    if (replica.cursor === before) return fail('BAD_REQUEST', 'the Hub returned a page that makes no progress before its head');
  }
  return { ok: true, cursor: replica.cursor, blocked: replica.blocked, pending: replica.pending.length, readerFloor: replica.readerFloor, conflicts: replica.confirmed.conflicts.map((c) => c.code), stateHash: stateHash(replica.confirmed) };
}

// A Hub that misbehaves, for the flows in hub.json: `fault` changes what the client is handed.
export function faultyHub(hub, fault) {
  const flip = (b64text) => { const x = Buffer.from(b64text, 'base64'); x[x.length - 1] ^= 1; return x.toString('base64'); };
  return {
    bootstrap: (...a) => {
      const r = hub.bootstrap(...a);
      if (!r.ok) return r;
      if (fault === 'lateMember') return { ...r, membership: r.membership.slice(0, -1) }; // a bootstrap copy made before the last record was appended
      if (fault === 'chain') return { ...r, membership: r.membership.map((m, i) => (i === r.membership.length - 1 ? { ...m, signature: flip(m.signature) } : m)) };
      if (fault === 'snapshotSignature') return { ...r, snapshot: { ...r.snapshot, signature: flip(r.snapshot.signature) } };
      return r;
    },
    pull: (...a) => {
      const r = hub.pull(...a);
      if (!r.ok || fault !== 'opSignature') return r;
      let done = false;
      return { ...r, entries: r.entries.map((e) => (!done && e.kind === 'op' ? ((done = true), { ...e, envelope: { ...e.envelope, signature: flip(e.envelope.signature) } }) : e)) };
    },
  };
}
