// Copyright 2026 Crescent Authors. MIT License.
// The reference Hub: protocol v2's journal rules held in memory, with no storage and no network. It exists so
// that the hub vectors have an executable definition; the SQLite Hub in packages/hub and the C++ Hub in
// native/core/sync must give the same answers to the same calls (SPEC section 8).
import { encode } from './cjson.mjs';
import { unb64 } from './b64.mjs';
import { sha256 } from './crypto.mjs';
import { ProtocolError, checkEnvelope, checkSnapshot, verifyEnvelope, verifySnapshot } from './envelope.mjs';
import { applyRecord, verifyChain } from './membership.mjs';

export const STALE_DAYS = 90;
export const MAX_BLOB_BYTES = 12 * 1024 * 1024; // a sealed snapshot file (SPEC 6.9, 8.8)
export const MAX_PULL_BYTES = 1024 * 1024 - 1024; // of whole entries, leaving room for the answer's own fields
export const MAX_BOOTSTRAP_BYTES = 48 * 1024 * 1024; // a whole bootstrap answer (SPEC 10, transport.json bodyLimits.bootstrap)
// One wraps entry of a bootstrap answer, {"epoch":E,"wrap":"W"}: 20 bytes around E's digits and W (base64, ASCII).
export const WRAP_ENTRY_BYTES = Buffer.byteLength(JSON.stringify({ epoch: 0, wrap: '' })) - '0'.length;

// The admission bound of SPEC 8.5: the largest body a bootstrap answer of a state can reach before the next call that is
// checked again. The body is the answer as the transport sends it, {epoch, head, compactedThrough, after, membership,
// wraps, snapshot} in JSON (its strings are ASCII, so canonical JSON and JSON.stringify have the same length), for the
// active member whose wraps are the longest. `head` is reserved at its widest (Number.MAX_SAFE_INTEGER, 16 digits),
// since appends move it unchecked, and `compactedThrough` at `after`, since compaction moves it unchecked but never past
// the snapshot's upTo (and never without a snapshot, when `after` is compactedThrough itself). The epoch, `after`, the
// chain, the wraps and the snapshot change only through calls that check this again, so they count as they are.
// records: how many membership records; recordBytes: their canonical JSON, summed; wrapBytes: the longest active
// member's wraps entries with the commas between them (0 for none); snapshotBytes: the snapshot's canonical JSON, or
// null for none.
export function bootstrapBound({ epoch, after, records, recordBytes, wrapBytes, snapshotBytes }) {
  const frame = Buffer.byteLength(JSON.stringify({ epoch, head: Number.MAX_SAFE_INTEGER, compactedThrough: after, after,
    membership: [], wraps: [], snapshot: null })) - 'null'.length;
  return frame + recordBytes + Math.max(records - 1, 0) + wrapBytes + (snapshotBytes ?? 'null'.length);
}
const DAY = 24 * 60 * 60 * 1000;
// The wraps a membership record addresses, as the wraps index keeps them.
const wrapsOf = (r) => r.type === 'member.add' ? [{ epoch: r.epoch, device: r.device, wrap: r.wrap }]
  : r.type === 'member.revoke' ? r.wraps.map((w) => ({ epoch: r.epoch, device: w.device, wrap: w.wrap })) : [];
const fail = (error, extra = {}) => ({ ok: false, error, ...extra });
const wrap = (fn) => (...a) => {
  try { return fn(...a); } catch (e) { if (e instanceof ProtocolError) return fail(e.code, e.message ? { message: e.message } : {}); throw e; }
};

export class RefHub {
  // maxBootstrapBytes: the bootstrap answer's limit (SPEC 8.5, 10); only a test lowers it.
  constructor({ maxBootstrapBytes = MAX_BOOTSTRAP_BYTES } = {}) {
    this.maxBootstrapBytes = maxBootstrapBytes;
    this.chain = null; this.records = []; this.head = 0; this.journal = new Map(); this.receipts = new Map(); this.lastDeviceSeq = new Map();
    this.acks = new Map(); this.lastSeen = new Map(); this.compactedThrough = 0; this.snapshot = null; this.wraps = []; // { epoch, device, wrap }
    this.commandIndex = new Map(); // `${device}\0${commandId}` -> deviceSeq, for receipts still held
    this.memberSeqs = [];  // seq of each membership record (0 = before a seed point), by index - 1
    this.epochStart = 0;   // seq of the record that began the current key epoch (0 = at or before a seed point)
    this.frozenFrom = null; // the Hub's own device while a move has frozen the Hub (SPEC 8.9): only it may still write
    this.blobs = new Map(); this.blobQuota = Infinity; // sealed files by hash (8.8); the quota is the host's setting, not the protocol's
    for (const name of ['createVault', 'appendMember', 'append', 'pull', 'ack', 'putSnapshot', 'compact', 'bootstrap', 'seed', 'putBlob', 'getBlob', 'deleteBlob', 'listBlobs', 'setBlobQuota', 'freeze', 'unfreeze', 'handover']) this[name] = wrap(this[name].bind(this));
  }
  // `writer`: the call writes the journal or a snapshot, which only ordinary members may do; the recovery member may read
  // (pull, ack, bootstrap) so a restored vault can be reached, and may sign membership records (4.4).
  #member(device, writer = false) {
    if (!this.chain) throw new ProtocolError('NOT_FOUND', 'no vault');
    const m = this.chain.members.get(device);
    if (!m) throw new ProtocolError('UNAUTHORIZED', 'unknown device');
    if (!m.active) throw new ProtocolError('DEVICE_REVOKED', 'device revoked');
    if (writer && m.role !== 'member') throw new ProtocolError('UNAUTHORIZED', 'the recovery key may not write the journal');
    return m;
  }
  // SPEC 8.9: a frozen Hub answers every write of another device UNAVAILABLE (retried with the same bytes by every client); reads go on.
  #unlessFrozen(device) {
    if (this.frozenFrom !== null && device !== this.frozenFrom) throw new ProtocolError('UNAVAILABLE', 'the Hub is being moved to another computer');
  }
  // Not protocol calls: the host's own (the vectors use them). `from` is the Hub's own device, which may still write while the Hub is frozen.
  freeze(from) { this.frozenFrom = from; return { ok: true }; }
  unfreeze() { this.frozenFrom = null; return { ok: true }; }
  // GET /v2/handover (8.9): the hub.move records this Hub keeps (none: a Hub that is only ever moved FROM by a Hub that keeps them) and its whole chain.
  handover(device, now = 0) {
    this.#member(device, true);
    this.#touch(device, now);
    return { ok: true, moves: [], membership: this.records };
  }
  #touch(device, now) { this.lastSeen.set(device, now); }
  // SPEC 8.5: a state that some active member could not bootstrap is refused (TOO_LARGE) before anything is stored. The
  // state is the one the call would leave: `chain` with `records`, `wraps` and `snapshot`.
  #checkBootstrap(chain, records, wraps, snapshot) {
    const longest = new Map();
    for (const w of wraps) {
      if (!chain.members.get(w.device)?.active) continue;
      const entry = WRAP_ENTRY_BYTES + String(w.epoch).length + Buffer.byteLength(w.wrap);
      longest.set(w.device, longest.has(w.device) ? longest.get(w.device) + 1 + entry : entry);
    }
    const bytes = bootstrapBound({ epoch: chain.epoch, after: snapshot ? snapshot.upTo : this.compactedThrough, records: records.length,
      recordBytes: records.reduce((n, r) => n + Buffer.byteLength(encode(r)), 0), wrapBytes: Math.max(0, ...longest.values()),
      snapshotBytes: snapshot ? Buffer.byteLength(encode(snapshot)) : null });
    if (bytes > this.maxBootstrapBytes) throw new ProtocolError('TOO_LARGE', 'a bootstrap answer would be over its limit');
  }
  #storeRecord(r) {
    const seq = ++this.head;
    this.journal.set(seq, { seq, kind: 'member', record: r });
    this.records.push(r);
    this.memberSeqs.push(seq);
    if (r.type !== 'member.add') this.epochStart = seq; // vault.create and member.revoke begin an epoch
    this.wraps.push(...wrapsOf(r));
    return seq;
  }
  // ---- files (SPEC 8.8): sealed bytes by their SHA-256, for active member-role devices only ----
  #blobHash(hash) {
    if (typeof hash !== 'string' || !/^[0-9a-f]{64}$/.test(hash)) throw new ProtocolError('BAD_REQUEST', 'hash');
    return hash;
  }
  // `bytes` is the sealed file in base64 (the vectors' encoding; the transport carries it raw).
  putBlob(device, hash, bytes, now = 0) {
    this.#unlessFrozen(device);
    this.#member(device, true);
    this.#blobHash(hash);
    let data;
    try { data = unb64(bytes); } catch { throw new ProtocolError('BAD_REQUEST', 'bytes'); }
    if (data.length === 0) throw new ProtocolError('BAD_REQUEST', 'empty');
    if (data.length > MAX_BLOB_BYTES) throw new ProtocolError('TOO_LARGE', 'file');
    if (sha256(data).toString('hex') !== hash) throw new ProtocolError('BLOB_MISMATCH', 'the bytes are not that hash');
    // the device is seen only when the call succeeds, as for every call that changes nothing else when it is refused. A file kept under this
    // hash whose bytes are not it (damaged where it is stored) is replaced, so a member that still has the file can put it back (8.8).
    const kept = this.blobs.get(hash);
    if (kept && sha256(kept).toString('hex') === hash) { this.#touch(device, now); return { ok: true, stored: false }; }
    let used = 0;
    for (const [h, b] of this.blobs) if (h !== hash) used += b.length;
    if (used + data.length > this.blobQuota) throw new ProtocolError('STORAGE_FULL', 'the Hub has no room for files');
    this.blobs.set(hash, Buffer.from(data));
    this.#touch(device, now);
    return { ok: true, stored: true };
  }
  getBlob(device, hash, now = 0) {
    this.#member(device, true);
    this.#blobHash(hash);
    const data = this.blobs.get(hash);
    if (!data || sha256(data).toString('hex') !== hash) throw new ProtocolError('NOT_FOUND', 'no such file');  // damaged is missing: put it back
    return { ok: true, bytes: data.toString('base64') };
  }
  deleteBlob(device, hash, now = 0) {
    this.#unlessFrozen(device);
    this.#member(device, true);
    this.#blobHash(hash);
    return { ok: true, deleted: this.blobs.delete(hash) };
  }
  // A page of the files after `after` ('' from the start), sorted by hash; `more`: files after the last one listed remain.
  listBlobs(device, after, limit, now = 0) {
    this.#member(device, true);
    if (after !== '') this.#blobHash(after);
    if (!Number.isInteger(limit) || limit < 1 || limit > 1000) throw new ProtocolError('BAD_REQUEST', 'limit');
    const rest = [...this.blobs.keys()].filter((hash) => hash > after).sort();
    return { ok: true, blobs: rest.slice(0, limit).map((hash) => ({ hash, bytes: this.blobs.get(hash).length })), more: rest.length > limit };
  }
  // The host's room for files, in bytes (not a protocol call: the vectors use it to reach STORAGE_FULL).
  setBlobQuota(bytes, now = 0) {
    this.blobQuota = bytes;
    return { ok: true };
  }
  createVault(record, now = 0) {
    if (this.chain) throw new ProtocolError('BAD_MEMBERSHIP', 'vault exists');
    if (record?.type !== 'vault.create') throw new ProtocolError('BAD_MEMBERSHIP', 'first record must create the vault');
    this.chain = applyRecord(null, record);
    this.#touch(record.device, now);
    return { ok: true, seq: this.#storeRecord(record), epoch: this.chain.epoch };
  }
  appendMember(record, now = 0) {
    this.#unlessFrozen(record?.signer);
    if (!this.chain) throw new ProtocolError('NOT_FOUND', 'no vault');
    const next = applyRecord(this.chain, record);
    // A device added after a rotation cannot read the older epochs: a snapshot of the new epoch must exist for it to start from (8.5).
    if (record.type === 'member.add' && next.epoch > 1 && !(this.snapshot && this.snapshot.keyEpoch === next.epoch)) throw new ProtocolError('SNAPSHOT_REQUIRED', 'store a snapshot of the current epoch first');
    this.#checkBootstrap(next, [...this.records, record], [...this.wraps, ...wrapsOf(record)], this.snapshot);
    this.chain = next;
    this.#touch(record.signer, now);
    return { ok: true, seq: this.#storeRecord(record), epoch: next.epoch };
  }
  append(envelope, now = 0) {
    this.#unlessFrozen(envelope?.device);
    checkEnvelope(envelope);
    if (!this.chain) throw new ProtocolError('NOT_FOUND', 'no vault');
    if (envelope.vault !== this.chain.vault) throw new ProtocolError('UNAUTHORIZED', 'wrong vault');
    const member = this.#member(envelope.device, true);
    if (!verifyEnvelope(envelope, member.publicKey)) throw new ProtocolError('BAD_SIGNATURE', 'envelope signature');
    const digest = sha256(Buffer.from(encode(envelope))).toString('hex');
    const last = this.lastDeviceSeq.get(envelope.device) ?? 0;
    const key = `${envelope.device}:${envelope.deviceSeq}`;
    const receipt = this.receipts.get(key);
    if (receipt) {
      if (receipt.digest !== digest) throw new ProtocolError('COMMAND_REUSED', 'deviceSeq used by different bytes');
      this.#touch(envelope.device, now);
      return { ok: true, seq: receipt.seq, duplicate: true };
    }
    if (envelope.deviceSeq <= last) { this.#touch(envelope.device, now); return { ok: true, seq: 0, duplicate: true }; } // already inside a snapshot
    if (envelope.keyEpoch !== this.chain.epoch) return fail('EPOCH_STALE', { epoch: this.chain.epoch });
    if (envelope.deviceSeq !== last + 1) return fail('DEVICE_SEQ_GAP', { expected: last + 1 });
    if (this.commandIndex.has(`${envelope.device}\0${envelope.commandId}`)) throw new ProtocolError('COMMAND_REUSED', 'commandId used twice');
    const seq = ++this.head;
    this.journal.set(seq, { seq, kind: 'op', envelope });
    this.receipts.set(key, { seq, digest, device: envelope.device, commandId: envelope.commandId });
    this.commandIndex.set(`${envelope.device}\0${envelope.commandId}`, envelope.deviceSeq);
    this.lastDeviceSeq.set(envelope.device, envelope.deviceSeq);
    this.#touch(envelope.device, now);
    return { ok: true, seq, duplicate: false };
  }
  pull(device, after = 0, limit = 100, now = 0) {
    this.#member(device);
    if (!Number.isSafeInteger(after) || after < 0 || !Number.isInteger(limit) || limit < 1 || limit > 1000) throw new ProtocolError('BAD_REQUEST', 'cursor or limit');
    if (after < this.compactedThrough) return fail('STALE_CURSOR', { compactedThrough: this.compactedThrough });
    this.#touch(device, now);
    // at most `limit` entries and at most MAX_PULL_BYTES of canonical JSON (always at least one entry): a client continues until it reaches `head`
    const entries = [];
    let bytes = 0;
    for (const e of [...this.journal.values()].filter((x) => x.seq > after).sort((a, b) => a.seq - b.seq)) {
      const size = Buffer.byteLength(encode(e.kind === 'op' ? { seq: e.seq, kind: 'op', envelope: e.envelope } : { seq: e.seq, kind: 'member', record: e.record })) + 1;
      if (entries.length >= limit || (entries.length > 0 && bytes + size > MAX_PULL_BYTES)) break;
      entries.push(e); bytes += size;
    }
    return { ok: true, head: this.head, compactedThrough: this.compactedThrough, entries };
  }
  ack(device, seq, now = 0) {
    this.#member(device);
    if (!Number.isSafeInteger(seq) || seq < 0 || seq > this.head) throw new ProtocolError('BAD_REQUEST', 'ack beyond head');
    this.acks.set(device, Math.max(this.acks.get(device) ?? 0, seq));
    this.#touch(device, now);
    return { ok: true, acked: this.acks.get(device) };
  }
  // Order of checks (8.4): structure, vault, author, signature, upTo <= head, keyEpoch = current, older than the stored one, then that
  // the snapshot covers the epoch start and its membershipIndex is the number of membership records at seq <= upTo.
  putSnapshot(snapshot, now = 0) {
    this.#unlessFrozen(snapshot?.device);
    checkSnapshot(snapshot);
    if (!this.chain) throw new ProtocolError('NOT_FOUND', 'no vault');
    if (snapshot.vault !== this.chain.vault) throw new ProtocolError('UNAUTHORIZED', 'wrong vault');
    const member = this.#member(snapshot.device, true);
    if (!verifySnapshot(snapshot, member.publicKey)) throw new ProtocolError('BAD_SIGNATURE', 'snapshot signature');
    if (snapshot.upTo > this.head) throw new ProtocolError('BAD_REQUEST', 'snapshot beyond the journal');
    if (snapshot.keyEpoch !== this.chain.epoch) return fail('EPOCH_STALE', { epoch: this.chain.epoch });
    if (this.snapshot && snapshot.upTo <= this.snapshot.upTo) { this.#touch(snapshot.device, now); return { ok: true, stored: false }; }
    if (snapshot.upTo < this.epochStart) throw new ProtocolError('BAD_REQUEST', 'snapshot does not cover the start of the key epoch');
    if (snapshot.membershipIndex !== this.memberSeqs.filter((q) => q <= snapshot.upTo).length) throw new ProtocolError('BAD_REQUEST', 'membershipIndex is not the count of records at or before upTo');
    // the author must have been an ordinary member when the snapshot was taken (the backup bundle is cut at that point), as well as now
    const atCheckpointChain = verifyChain(this.records.slice(0, snapshot.membershipIndex));
    const atCheckpoint = atCheckpointChain.members.get(snapshot.device);
    if (!atCheckpoint || !atCheckpoint.active || atCheckpoint.role !== 'member') throw new ProtocolError('UNAUTHORIZED', 'the author was not an ordinary member at the checkpoint');
    // the counters are the last deviceSeq of every device that is ACTIVE at the checkpoint (a revoked device can no longer write, so its counter is
    // not needed): the stored snapshot's counters plus the journal after it, restricted to those devices
    const active = new Set([...atCheckpointChain.members].filter(([, m]) => m.active).map(([d]) => d));
    for (const d of Object.keys(snapshot.deviceSeqs)) if (!active.has(d)) throw new ProtocolError('BAD_SNAPSHOT', 'a counter for a device that is not active at the checkpoint');
    let floor = this.snapshot?.minReaderVersion ?? 2;
    const expected = { ...(this.snapshot?.deviceSeqs ?? {}) };
    for (const [seq, e] of this.journal) {
      if (seq > (this.snapshot?.upTo ?? 0) && seq <= snapshot.upTo && e.kind === 'op') {
        expected[e.envelope.device] = Math.max(expected[e.envelope.device] ?? 0, e.envelope.deviceSeq);
        floor = Math.max(floor, e.envelope.minReaderVersion);
      }
    }
    for (const d of Object.keys(expected)) if (!active.has(d)) delete expected[d];
    if (snapshot.minReaderVersion < floor) throw new ProtocolError('BAD_SNAPSHOT', 'minReaderVersion understates what the covered journal needs');
    const given = snapshot.deviceSeqs;
    if (Object.keys(expected).length !== Object.keys(given).length || Object.entries(expected).some(([d, n]) => given[d] !== n)) throw new ProtocolError('BAD_SNAPSHOT', 'deviceSeqs are not the counters at upTo');
    this.#checkBootstrap(this.chain, this.records, this.wraps, snapshot);
    this.snapshot = snapshot;
    this.#touch(snapshot.device, now); // liveness is recorded for a snapshot that was acknowledged, not for one that was refused
    return { ok: true, stored: true };
  }
  compact(now = 0) {
    if (!this.chain) throw new ProtocolError('NOT_FOUND', 'no vault');
    const stale = [], fresh = [];
    for (const [device, m] of this.chain.members) {
      if (!m.active || m.role !== 'member') continue; // the Recovery Kit holder is not a live device and never holds compaction back
      const seen = this.lastSeen.get(device) ?? 0;
      (now - seen > STALE_DAYS * DAY ? stale : fresh).push(device);
    }
    if (!this.snapshot) return { ok: true, compactedThrough: this.compactedThrough, stale: stale.sort() };
    const through = Math.min(this.snapshot.upTo, ...fresh.map((d) => this.acks.get(d) ?? 0));
    if (through > this.compactedThrough) {
      for (const [seq, e] of [...this.journal]) {
        if (seq > through) continue;
        if (e.kind === 'op') { this.journal.delete(seq); this.receipts.delete(`${e.envelope.device}:${e.envelope.deviceSeq}`); this.commandIndex.delete(`${e.envelope.device}\0${e.envelope.commandId}`); }
      }
      this.compactedThrough = through;
    }
    return { ok: true, compactedThrough: this.compactedThrough, stale: stale.sort() };
  }
  bootstrap(device, now = 0) {
    this.#member(device);
    this.#touch(device, now);
    // `after`: where the tail starts. With a snapshot the state already contains everything up to snapshot.upTo, even when compaction lags behind it.
    return { ok: true, epoch: this.chain.epoch, head: this.head, compactedThrough: this.compactedThrough, after: this.snapshot ? this.snapshot.upTo : this.compactedThrough, membership: this.records, wraps: this.wraps.filter((w) => w.device === device).map(({ epoch, wrap }) => ({ epoch, wrap })).sort((a, b) => a.epoch - b.epoch), snapshot: this.snapshot };
  }
  // Starts a Hub from a backup bundle's checkpoint: the membership chain AS OF the snapshot (its length is snapshot.membershipIndex) and the
  // snapshot, written by an ordinary member of that chain. Everything is checked before anything is stored.
  seed({ membership, snapshot }, now = 0) {
    if (this.chain) throw new ProtocolError('BAD_MEMBERSHIP', 'vault exists');
    checkSnapshot(snapshot);
    if (!Array.isArray(membership)) throw new ProtocolError('BAD_MEMBERSHIP', 'membership');
    const chain = verifyChain(membership);
    const author = chain.members.get(snapshot.device);
    if (!author || !author.active || author.role !== 'member') throw new ProtocolError('UNAUTHORIZED', 'snapshot author');
    if (snapshot.vault !== chain.vault || !verifySnapshot(snapshot, author.publicKey)) throw new ProtocolError('BAD_SIGNATURE', 'snapshot signature');
    if (snapshot.membershipIndex !== chain.index || snapshot.keyEpoch !== chain.epoch) throw new ProtocolError('BAD_REQUEST', 'the chain must end where the snapshot was taken');
    for (const d of Object.keys(snapshot.deviceSeqs)) if (!chain.members.get(d)?.active) throw new ProtocolError('BAD_SNAPSHOT', 'a counter for a device that is not active at the checkpoint');
    const wraps = membership.flatMap(wrapsOf);
    this.#checkBootstrap(chain, membership, wraps, snapshot);
    this.chain = chain; this.records = membership.slice(); this.memberSeqs = membership.map(() => 0); this.epochStart = 0;
    this.head = snapshot.upTo; this.compactedThrough = snapshot.upTo; this.snapshot = snapshot;
    for (const [d, n] of Object.entries(snapshot.deviceSeqs)) this.lastDeviceSeq.set(d, n);
    // Not push(...wraps): a long history has more wraps than a call takes arguments (about 138,000 for 2,200 Kit
    // replacements at 63 seats), which threw after the chain was installed and left a half-seeded Hub.
    this.wraps = this.wraps.concat(wraps);
    for (const d of chain.members.keys()) this.lastSeen.set(d, now);
    return { ok: true, head: this.head, epoch: chain.epoch };
  }
}
