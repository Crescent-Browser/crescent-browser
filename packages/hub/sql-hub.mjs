// Copyright 2026 Crescent Authors. MIT License.
// The persistent Hub of protocol v2 (SPEC section 8) on synchronous SQLite storage. It gives the same answers as the reference Hub
// (packages/protocol/src/refhub.mjs), in the same order of checks, but keeps its state in a SQLite file so it survives a restart.
//
// Storage boundary only: the transport authenticates the caller and the Hub checks what SPEC 8 says it checks (structure, membership,
// signatures, counters). It never opens a command or a snapshot; it holds ciphertext.
//
// Each storage call uses one synchronous host transaction. A refusal (an { ok:false } answer or a thrown ProtocolError) rolls the
// whole call back. The membership chain is rebuilt from the stored records with verifyChain when the database is opened
// and refreshed whenever the stored chain is not the one held: another length, or another record at its tip (another
// connection appended records, or replaced the whole chain with one of the same length, as a discard and a seed do).
import { encode } from '../protocol/src/cjson.mjs';
import { sha256 } from '../protocol/src/crypto.mjs';
import { ProtocolError, checkEnvelope, checkSnapshot, verifyEnvelope, verifySnapshot } from '../protocol/src/envelope.mjs';
import { applyRecord, checkRecordShape, recordHash, verifyChain } from '../protocol/src/membership.mjs';
import { unb64 } from '../protocol/src/b64.mjs';
// the one definition of the 90-day rule (SPEC 8.4), of the pull page size (8.3) and of the bootstrap answer's limit and
// its admission bound (8.5, 10)
import { STALE_DAYS, MAX_PULL_BYTES, MAX_BLOB_BYTES, MAX_BOOTSTRAP_BYTES, WRAP_ENTRY_BYTES, bootstrapBound } from '../protocol/src/refhub.mjs';
import { SqlHostingTransfer } from './sql-hosting.mjs';

// 2 adds the files table (SPEC 8.8); a version-1 database gains it when opened.
export const SCHEMA_VERSION = 2;
const DAY = 24 * 60 * 60 * 1000;

// The database could not be opened or is damaged. This is never a protocol answer: it is thrown, not returned as { ok:false }.
export class HubDatabaseError extends Error {
  constructor(message, code, options) { super(message, options); this.name = 'HubDatabaseError'; this.code = code; }
}

// Sealed files by their SHA-256 (8.8); the room for them is the host's setting, kept in hub_meta as 'blob_quota' (no row: no limit).
const BLOBS_SCHEMA = `
CREATE TABLE blobs (hash TEXT PRIMARY KEY CHECK (length(hash) = 64), size INTEGER NOT NULL CHECK (size >= 1), body BLOB NOT NULL);
`;
const SCHEMA = `
CREATE TABLE hub_meta (key TEXT PRIMARY KEY, value TEXT NOT NULL);
-- the head counter never moves backwards (8.1); epoch_start is the seq of the record that began the current key epoch (0 = at or before a seed point)
CREATE TABLE hub_state (
  id INTEGER PRIMARY KEY CHECK (id = 1),
  head INTEGER NOT NULL CHECK (head >= 0),
  compacted_through INTEGER NOT NULL CHECK (compacted_through >= 0),
  epoch_start INTEGER NOT NULL CHECK (epoch_start >= 0)
);
INSERT INTO hub_state (id, head, compacted_through, epoch_start) VALUES (1, 0, 0, 0);
-- the membership chain, by index (1-based); seq is its place in the journal (0 = it came with a seed point and has no journal entry)
CREATE TABLE records (
  idx INTEGER PRIMARY KEY CHECK (idx >= 1),
  seq INTEGER NOT NULL CHECK (seq >= 0),
  type TEXT NOT NULL,
  body TEXT NOT NULL
);
-- the journal: an op carries its canonical envelope text, a member entry points at its record
CREATE TABLE journal (
  seq INTEGER PRIMARY KEY CHECK (seq >= 1),
  kind TEXT NOT NULL CHECK (kind IN ('op', 'member')),
  member_idx INTEGER REFERENCES records (idx),
  device TEXT,
  device_seq INTEGER,
  body TEXT,
  min_reader INTEGER,  -- the reader floor the op carries (envelope.minReaderVersion): a snapshot's floor may not understate what it covers (8.4)
  CHECK ((kind = 'op' AND member_idx IS NULL AND device IS NOT NULL AND device_seq IS NOT NULL AND body IS NOT NULL AND min_reader IS NOT NULL)
      OR (kind = 'member' AND member_idx IS NOT NULL AND device IS NULL AND device_seq IS NULL AND body IS NULL AND min_reader IS NULL))
);
-- one receipt per stored op; compaction deletes the op and, through the foreign key, its receipt (8.4)
CREATE TABLE receipts (
  device TEXT NOT NULL,
  device_seq INTEGER NOT NULL,
  seq INTEGER NOT NULL UNIQUE REFERENCES journal (seq) ON DELETE CASCADE,
  digest TEXT NOT NULL,
  command_id TEXT NOT NULL,
  PRIMARY KEY (device, device_seq),
  UNIQUE (device, command_id)
);
CREATE TABLE counters (device TEXT PRIMARY KEY, last_seq INTEGER NOT NULL CHECK (last_seq >= 0));
CREATE TABLE acks (device TEXT PRIMARY KEY, seq INTEGER NOT NULL CHECK (seq >= 0));
CREATE TABLE last_seen (device TEXT PRIMARY KEY, at INTEGER NOT NULL);
-- the wraps index: the wrap of each epoch's vault key addressed to each device, in chain order
CREATE TABLE wraps (
  id INTEGER PRIMARY KEY,
  record_idx INTEGER NOT NULL REFERENCES records (idx),
  epoch INTEGER NOT NULL,
  device TEXT NOT NULL,
  wrap TEXT NOT NULL
);
CREATE INDEX wraps_by_device ON wraps (device, epoch, id);
-- the latest snapshot, canonical text; up_to, key_epoch, membership_index and device_seqs repeat what is inside it so the append path never parses it
CREATE TABLE snapshot (
  id INTEGER PRIMARY KEY CHECK (id = 1),
  up_to INTEGER NOT NULL,
  key_epoch INTEGER NOT NULL,
  membership_index INTEGER NOT NULL,
  device_seqs TEXT NOT NULL,
  min_reader_version INTEGER NOT NULL,
  body TEXT NOT NULL
);
` + BLOBS_SCHEMA;

const fail = (error, extra = {}) => ({ ok: false, error, ...extra });
const finite = (now) => { if (typeof now !== 'number' || !Number.isFinite(now)) throw new TypeError('now must be a finite number of milliseconds'); return now; };
// What the Hub stores is the canonical text it wrote itself, so the standard parser is exact (and fast on a 24 MiB snapshot).
const unjson = (text) => JSON.parse(text);

class RefusedCall extends Error {
  constructor(answer) {
    super('roll back refused Hub call');
    this.answer = answer;
  }
}

export class SqlHub {
  #transaction;
  #encodeSnapshot;
  #allowRecoveryReplacement;
  #db;
  #stmts = new Map();
  #chain = null;
  #tip = null; // the stored text of the record at the held chain's tip, once checked against it (#loadChain)
  #closed = false;
  #hosting;
  #maxBootstrapBytes;
  #snapshotSize;

  // The adapter owns connection settings, including foreign keys. transaction(callback) must serialize writers,
  // return the callback's result after commit, and roll back and rethrow the same error if the callback throws.
  // snapshotSize: an SQL expression over the snapshot row's `body` that gives the snapshot's size in bytes of canonical
  // JSON (an adapter whose encodeSnapshot stores a reference to the bytes says where it keeps their size).
  // maxBootstrapBytes: the bootstrap answer's limit (SPEC 10); only a test lowers it.
  constructor(db, transaction, {
    sharedDatabase = false, encodeSnapshot = encode, schemaVersion = String(SCHEMA_VERSION), allowRecoveryReplacement = false,
    hostedService = false, snapshotSize = 'octet_length(body)', maxBootstrapBytes = MAX_BOOTSTRAP_BYTES,
  } = {}) {
    try {
      this.#db = db;
      this.#transaction = transaction;
      this.#encodeSnapshot = encodeSnapshot;
      this.#allowRecoveryReplacement = allowRecoveryReplacement;
      this.#snapshotSize = snapshotSize;
      this.#maxBootstrapBytes = maxBootstrapBytes;
      this.#initSchema(sharedDatabase, schemaVersion);
      this.#hosting = new SqlHostingTransfer({ get: this.#get.bind(this), all: this.#all.bind(this),
        run: this.#run.bind(this), exec: (sql) => this.#db.exec(sql) }, { hostedService });
    } catch (e) {
      this.#closed = true;
      this.#stmts.clear();
      try { db.close(); } catch { /* already closed */ }
      throw e;
    }
  }
  close() {
    if (this.#closed) return;
    this.#closed = true;
    this.#stmts.clear();
    this.#db.close();
  }

  // ---- storage plumbing ------------------------------------------------------------------------------------------------------
  #st(sql) {
    let s = this.#stmts.get(sql);
    if (!s) { s = this.#db.prepare(sql); this.#stmts.set(sql, s); }
    return s;
  }
  #get(sql, ...params) { return this.#st(sql).get(...params); }
  #all(sql, ...params) { return this.#st(sql).all(...params); }
  #run(sql, ...params) { return this.#st(sql).run(...params); }

  #initSchema(sharedDatabase, schemaVersion) {
    this.#transaction(() => {
      if (this.#get('PRAGMA foreign_keys')?.foreign_keys !== 1) {
        throw new HubDatabaseError('Hub storage requires SQLite foreign keys', 'FOREIGN_KEYS_DISABLED');
      }
      const tables = this.#all("SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%'").map((r) => r.name);
      if (tables.length === 0 || (sharedDatabase && !tables.includes('hub_meta'))) {
        this.#db.exec(SCHEMA);
        this.#run("INSERT INTO hub_meta (key, value) VALUES ('schema_version', ?)", schemaVersion);
      } else {
        if (!tables.includes('hub_meta')) throw new HubDatabaseError('not a Crescent v2 Hub database', 'NOT_A_HUB_DATABASE');
        let found = this.#get("SELECT value FROM hub_meta WHERE key = 'schema_version'")?.value;
        if (schemaVersion === String(SCHEMA_VERSION) && found === '1') {  // the files table came with version 2
          this.#db.exec(BLOBS_SCHEMA);
          this.#run("UPDATE hub_meta SET value = ? WHERE key = 'schema_version'", String(SCHEMA_VERSION));
          found = String(SCHEMA_VERSION);
        }
        if (found !== schemaVersion) throw new HubDatabaseError(`unsupported Hub database schema version ${found ?? '(none)'}; this build reads ${schemaVersion}`, 'UNSUPPORTED_SCHEMA_VERSION');
      }
      this.#loadChain();
    });
  }

  // The chain state is derived data: rebuilt from the stored records on open, and again whenever the stored chain is not the one held
  // (another connection appended records, a refused call is behind us, or another connection wiped the chain and stored another one of
  // the same length: a discarded move home and a seed). The chain held is reused only while the stored tip is its tip: each record
  // carries the hash of the one before it, so the same tip is the same chain. Called with the write lock held, so it sees committed state only.
  #loadChain() {
    const tip = this.#get('SELECT idx, body FROM records ORDER BY idx DESC LIMIT 1');
    if (!tip) { this.#chain = null; this.#tip = null; return; }
    if (tip.idx === this.#chain?.index) {
      if (tip.body === this.#tip) return;
      let held = false;
      try {
        held = recordHash(unjson(tip.body)) === this.#chain.head;
      } catch {
        // A tip that does not even parse is not the chain held: verifyChain below says what is wrong with it.
      }
      if (held) { this.#tip = tip.body; return; }
    }
    try {
      this.#chain = verifyChain(this.#all('SELECT body FROM records ORDER BY idx').map((r) => unjson(r.body)));
      this.#tip = tip.body;
    } catch (e) {
      if (e instanceof ProtocolError) throw new HubDatabaseError(`the stored membership chain does not verify (${e.code}: ${e.message})`, 'CORRUPT_DATABASE', { cause: e });
      throw e;
    }
  }

  // Runs one call as one transaction. `run(ctx)` returns the answer; an answer with ok:false (and any throw) rolls everything back.
  // A new chain state is applied to the object only after COMMIT: ctx.chain.
  #tx(run, { writable = true } = {}) {
    const ctx = { chain: undefined };
    try {
      const answer = this.#transaction(() => {
        this.#loadChain();
        if (writable) {
          const phase = this.#hosting.state()?.phase;
          if (phase === 'moved') throw new RefusedCall(fail('HUB_MOVED'));
          if (phase && phase !== 'active') throw new RefusedCall(fail('MOVE_IN_PROGRESS'));
        }
        const result = run(ctx);
        if (!result.ok) throw new RefusedCall(result);
        return result;
      });
      if (ctx.chain !== undefined) { this.#chain = ctx.chain; this.#tip = null; }
      return answer;
    } catch (error) {
      if (error instanceof RefusedCall) return error.answer;
      throw error;
    }
  }
  // A ProtocolError is the Hub's answer { ok:false, error }; anything else is a fault of the process or the store and propagates.
  #guard(fn) {
    if (this.#closed) throw new Error('the Hub is closed');
    try { return fn(); } catch (e) {
      if (e instanceof ProtocolError) return fail(e.code, e.message ? { message: e.message } : {});
      throw e;
    }
  }

  // ---- the same helpers as the reference Hub ---------------------------------------------------------------------------------
  // `writer`: the call writes the journal or a snapshot, which only ordinary members may do (4.4).
  #member(device, writer = false, chain = this.#chain) {
    if (!chain) throw new ProtocolError('NOT_FOUND', 'no vault');
    const m = chain.members.get(device);
    if (!m) throw new ProtocolError('UNAUTHORIZED', 'unknown device');
    if (!m.active) throw new ProtocolError('DEVICE_REVOKED', 'device revoked');
    if (writer && m.role !== 'member') throw new ProtocolError('UNAUTHORIZED', 'the recovery key may not write the journal');
    return m;
  }
  // The transport verifies each request against the verified membership chain.
  memberForAuthentication(device) {
    return this.#guard(() => this.#transaction(() => {
      this.#loadChain();
      const member = this.#chain?.members.get(device);
      if (!member) return null;
      return { active: member.active, role: member.role, publicKey: Buffer.from(member.publicKey) };
    }));
  }
  #touch(device, now) {
    this.#run('INSERT INTO last_seen (device, at) VALUES (?, ?) ON CONFLICT (device) DO UPDATE SET at = excluded.at', device, finite(now));
  }
  #state() { return this.#get('SELECT head, compacted_through AS compactedThrough, epoch_start AS epochStart FROM hub_state WHERE id = 1'); }
  #nextSeq() { return this.#get('UPDATE hub_state SET head = head + 1 WHERE id = 1 RETURNING head').head; }
  #snapshotRow() { return this.#get('SELECT up_to AS upTo, key_epoch AS keyEpoch, membership_index AS membershipIndex, device_seqs AS deviceSeqs, min_reader_version AS minReaderVersion FROM snapshot WHERE id = 1'); }
  #indexWraps(r) {
    const add = (device, wrap) => this.#run('INSERT INTO wraps (record_idx, epoch, device, wrap) VALUES (?, ?, ?, ?)', r.index, r.epoch, device, wrap);
    if (r.type === 'member.add') add(r.device, r.wrap);
    if (r.type === 'member.revoke') for (const w of r.wraps) add(w.device, w.wrap);
  }
  #storeRecord(r) {
    const seq = this.#nextSeq();
    this.#run('INSERT INTO records (idx, seq, type, body) VALUES (?, ?, ?, ?)', r.index, seq, r.type, encode(r));
    this.#run("INSERT INTO journal (seq, kind, member_idx) VALUES (?, 'member', ?)", seq, r.index);
    if (r.type !== 'member.add') this.#run('UPDATE hub_state SET epoch_start = ? WHERE id = 1', seq); // vault.create and member.revoke begin an epoch
    this.#indexWraps(r);
    return seq;
  }

  // A state that some active member could not bootstrap: its bootstrap answer (8.5), the whole chain, that member's wraps
  // and the snapshot, could reach more than the transport's limit (SPEC 10) before the next call that is checked again
  // (refhub.mjs, bootstrapBound). Checked at the end of every call that adds to the chain or replaces the snapshot, in
  // its transaction, so the refusal (TOO_LARGE) stores nothing.
  #checkBootstrap(chain) {
    if (!chain) return;
    const records = this.#get('SELECT COUNT(*) AS n, COALESCE(SUM(length(CAST(body AS BLOB))), 0) AS bytes FROM records');
    const snapshot = this.#get(`SELECT up_to AS upTo, ${this.#snapshotSize} AS bytes FROM snapshot WHERE id = 1`);
    let wrapBytes = 0;
    for (const row of this.#all(`SELECT device, COUNT(*) AS n, SUM(length(CAST(wrap AS BLOB)) + length(CAST(epoch AS TEXT))) AS bytes
        FROM wraps GROUP BY device`)) {
      if (chain.members.get(row.device)?.active) wrapBytes = Math.max(wrapBytes, row.bytes + row.n * WRAP_ENTRY_BYTES + row.n - 1);
    }
    const bytes = bootstrapBound({ epoch: chain.epoch, after: snapshot ? snapshot.upTo : this.#state().compactedThrough,
      records: records.n, recordBytes: records.bytes, wrapBytes, snapshotBytes: snapshot ? Number(snapshot.bytes) : null });
    if (bytes > this.#maxBootstrapBytes) throw new ProtocolError('TOO_LARGE', 'a bootstrap answer would be over its limit');
  }

  // ---- the calls (SPEC 8.2 - 8.6) --------------------------------------------------------------------------------------------
  createVault(record, now = 0) {
    return this.#guard(() => this.#tx((ctx) => {
      if (this.#chain) throw new ProtocolError('BAD_MEMBERSHIP', 'vault exists');
      // An upload's booking (its preflight) holds this Hub for that vault until it is staged or stopped: no vault starts here.
      if (this.#hosting.booking()) return fail('MOVE_IN_PROGRESS');
      if (record?.type !== 'vault.create') throw new ProtocolError('BAD_MEMBERSHIP', 'first record must create the vault');
      const next = applyRecord(null, record);
      this.#touch(record.device, now);
      const seq = this.#storeRecord(record);
      ctx.chain = next;
      return { ok: true, seq, epoch: next.epoch };
    }));
  }

  appendMember(record, now = 0) {
    return this.#guard(() => this.#tx((ctx) => {
      const answer = this.#appendMember(ctx, record, now);
      this.#checkBootstrap(ctx.chain);
      return answer;
    }));
  }

  #appendMember(ctx, record, now, checkpointFollows = false) {
    const chain = ctx.chain ?? this.#chain;
    if (!chain) throw new ProtocolError('NOT_FOUND', 'no vault');
    const next = applyRecord(chain, record);
    // An ordinary add after rotation needs a checkpoint it can open without the older epoch keys (8.5).
    if (record.type === 'member.add' && next.epoch > 1 && !checkpointFollows && this.#snapshotRow()?.keyEpoch !== next.epoch) {
      throw new ProtocolError('SNAPSHOT_REQUIRED', 'store a snapshot of the current epoch first');
    }
    this.#touch(record.signer, now);
    const seq = this.#storeRecord(record);
    ctx.chain = next;
    return { ok: true, seq, epoch: next.epoch };
  }

  // A verified Recovery Kit replaces one ordinary device and installs the new epoch checkpoint as one Hub transaction.
  replaceMember(record, revoke, checkpoint, now = 0) {
    return this.#guard(() => {
      if (!this.#allowRecoveryReplacement) return fail('UNAUTHORIZED');
      checkRecordShape(record);
      checkRecordShape(revoke);
      if (record.type !== 'member.add' || record.role !== 'member' || revoke.type !== 'member.revoke' ||
          revoke.signer !== record.device || revoke.device === record.device) return fail('BAD_MEMBERSHIP');
      return this.#tx((ctx) => {
        if (this.#member(record.signer).role !== 'recovery' || this.#member(revoke.device).role !== 'member') return fail('UNAUTHORIZED');
        checkSnapshot(checkpoint);
        if (checkpoint.device !== record.device || checkpoint.vault !== record.vault ||
            checkpoint.keyEpoch !== revoke.epoch || checkpoint.membershipIndex !== revoke.index) return fail('BAD_SNAPSHOT');
        // No reader can see the staged add. A bad revoke or checkpoint rolls both staged records back.
        this.#appendMember(ctx, record, now, true);
        const removed = this.#appendMember(ctx, revoke, now);
        if (checkpoint.upTo !== removed.seq) return fail('BAD_SNAPSHOT');
        const stored = this.#putSnapshot(checkpoint, now, ctx.chain);
        if (!stored.ok) return stored;
        if (!stored.stored) return fail('BAD_SNAPSHOT');
        this.#checkBootstrap(ctx.chain);
        return removed;
      });
    });
  }

  // The retry of a replacement (replaceMember) whose add is already stored, exactly: it is answered as done, with the
  // revocation's seq, only once its revocation is stored too and so is a checkpoint that covers it (membershipIndex at or
  // past the revocation: the one the replacement installed, or a later one). The add and the revocation may have been
  // stored by two ordinary membership calls instead, and then no checkpoint of the new epoch came with them: a client
  // told the replacement is done would bootstrap without it, and an add at that epoch needs it (SNAPSHOT_REQUIRED).
  // Answers null for an add that is not stored: not a retry.
  replacedMember(record, revoke) {
    return this.#guard(() => this.#transaction(() => {
      const stored = (r) => this.#get('SELECT seq, body FROM records WHERE idx = ?', r.index);
      if (stored(record)?.body !== encode(record)) return null;
      const removed = stored(revoke);
      if (removed?.body !== encode(revoke)) return fail('BAD_MEMBERSHIP');
      if ((this.#snapshotRow()?.membershipIndex ?? 0) < revoke.index) return fail('SNAPSHOT_REQUIRED');
      return { ok: true, seq: removed.seq, epoch: revoke.epoch, duplicate: true };
    }));
  }

  append(envelope, now = 0) {
    return this.#guard(() => {
      checkEnvelope(envelope); // structure needs no state: refuse before taking the write lock
      return this.#tx(() => {
        if (!this.#chain) throw new ProtocolError('NOT_FOUND', 'no vault');
        if (envelope.vault !== this.#chain.vault) throw new ProtocolError('UNAUTHORIZED', 'wrong vault');
        const member = this.#member(envelope.device, true);
        if (!verifyEnvelope(envelope, member.publicKey)) throw new ProtocolError('BAD_SIGNATURE', 'envelope signature');
        const text = encode(envelope);
        const digest = sha256(Buffer.from(text)).toString('hex');
        const last = this.#get('SELECT last_seq AS n FROM counters WHERE device = ?', envelope.device)?.n ?? 0;
        const receipt = this.#get('SELECT seq, digest FROM receipts WHERE device = ? AND device_seq = ?', envelope.device, envelope.deviceSeq);
        if (receipt) {
          if (receipt.digest !== digest) throw new ProtocolError('COMMAND_REUSED', 'deviceSeq used by different bytes');
          this.#touch(envelope.device, now);
          return { ok: true, seq: receipt.seq, duplicate: true };
        }
        if (envelope.deviceSeq <= last) { this.#touch(envelope.device, now); return { ok: true, seq: 0, duplicate: true }; } // already inside a snapshot
        if (envelope.keyEpoch !== this.#chain.epoch) return fail('EPOCH_STALE', { epoch: this.#chain.epoch });
        if (envelope.deviceSeq !== last + 1) return fail('DEVICE_SEQ_GAP', { expected: last + 1 });
        if (this.#get('SELECT 1 AS hit FROM receipts WHERE device = ? AND command_id = ?', envelope.device, envelope.commandId)) throw new ProtocolError('COMMAND_REUSED', 'commandId used twice');
        const seq = this.#nextSeq();
        this.#run("INSERT INTO journal (seq, kind, device, device_seq, body, min_reader) VALUES (?, 'op', ?, ?, ?, ?)", seq, envelope.device, envelope.deviceSeq, text, envelope.minReaderVersion);
        this.#run('INSERT INTO receipts (device, device_seq, seq, digest, command_id) VALUES (?, ?, ?, ?, ?)', envelope.device, envelope.deviceSeq, seq, digest, envelope.commandId);
        this.#run('INSERT INTO counters (device, last_seq) VALUES (?, ?) ON CONFLICT (device) DO UPDATE SET last_seq = excluded.last_seq', envelope.device, envelope.deviceSeq);
        this.#touch(envelope.device, now);
        return { ok: true, seq, duplicate: false };
      });
    });
  }

  pull(device, after = 0, limit = 100, now = 0) {
    return this.#guard(() => this.#tx(() => {
      this.#member(device);
      if (!Number.isSafeInteger(after) || after < 0 || !Number.isInteger(limit) || limit < 1 || limit > 1000) throw new ProtocolError('BAD_REQUEST', 'cursor or limit');
      const { head, compactedThrough } = this.#state();
      if (after < compactedThrough) return fail('STALE_CURSOR', { compactedThrough });
      this.#touch(device, now);
      // at most `limit` entries and at most MAX_PULL_BYTES of canonical JSON (always at least one entry): a client continues until it reaches `head`.
      // Rows are read a few at a time so a page of large entries never loads more than it returns.
      const entries = [];
      let bytes = 0, cursor = after, full = false;
      while (!full && entries.length < limit) {
        const rows = this.#all('SELECT j.seq AS seq, j.kind AS kind, j.body AS body, r.body AS record FROM journal j LEFT JOIN records r ON r.idx = j.member_idx WHERE j.seq > ? ORDER BY j.seq LIMIT ?', cursor, Math.min(16, limit - entries.length));
        if (rows.length === 0) break;
        for (const r of rows) {
          const entry = r.kind === 'op' ? { seq: r.seq, kind: 'op', envelope: unjson(r.body) } : { seq: r.seq, kind: 'member', record: unjson(r.record) };
          const size = Buffer.byteLength(encode(entry)) + 1;
          if (entries.length > 0 && bytes + size > MAX_PULL_BYTES) { full = true; break; }
          entries.push(entry); bytes += size; cursor = r.seq;
        }
      }
      return { ok: true, head, compactedThrough, entries };
    }, { writable: false }));
  }

  // ---- files (8.8): the same checks, in the same order, as the reference Hub ----
  #blobHash(hash) {
    if (typeof hash !== 'string' || !/^[0-9a-f]{64}$/.test(hash)) throw new ProtocolError('BAD_REQUEST', 'hash');
    return hash;
  }
  putBlob(device, hash, bytes, now = 0) {
    finite(now);
    return this.#guard(() => this.#tx(() => {
      this.#member(device, true);
      this.#blobHash(hash);
      let data;
      try { data = unb64(bytes); } catch { throw new ProtocolError('BAD_REQUEST', 'bytes'); }
      if (data.length === 0) throw new ProtocolError('BAD_REQUEST', 'empty');
      if (data.length > MAX_BLOB_BYTES) throw new ProtocolError('TOO_LARGE', 'file');
      if (sha256(data).toString('hex') !== hash) throw new ProtocolError('BLOB_MISMATCH', 'the bytes are not that hash');
      // a file kept under this hash is acknowledged when its bytes are the hash; damaged ones are replaced (8.8)
      const kept = this.#get('SELECT body FROM blobs WHERE hash = ?', hash);
      if (kept && sha256(Buffer.from(kept.body)).toString('hex') === hash) { this.#touch(device, now); return { ok: true, stored: false }; }
      // the bytes kept, not the size column: a damaged file counts as what it now is, as on the other Hubs
      const used = this.#get('SELECT COALESCE(SUM(length(body)), 0) AS n FROM blobs WHERE hash <> ?', hash).n;
      const quota = this.#get("SELECT value FROM hub_meta WHERE key = 'blob_quota'")?.value;
      if (quota !== undefined && used + data.length > Number(quota)) throw new ProtocolError('STORAGE_FULL', 'the Hub has no room for files');
      this.#run('INSERT INTO blobs (hash, size, body) VALUES (?, ?, ?) ON CONFLICT (hash) DO UPDATE SET size = excluded.size, body = excluded.body', hash, data.length, data);
      this.#touch(device, now);
      return { ok: true, stored: true };
    }));
  }
  getBlob(device, hash, now = 0) {
    finite(now);
    return this.#guard(() => this.#tx(() => {
      this.#member(device, true);
      this.#blobHash(hash);
      const row = this.#get('SELECT body FROM blobs WHERE hash = ?', hash);
      if (!row || sha256(Buffer.from(row.body)).toString('hex') !== hash) throw new ProtocolError('NOT_FOUND', 'no such file');  // damaged is missing
      return { ok: true, bytes: Buffer.from(row.body).toString('base64') };
    }, { writable: false }));
  }
  deleteBlob(device, hash, now = 0) {
    finite(now);
    return this.#guard(() => this.#tx(() => {
      this.#member(device, true);
      this.#blobHash(hash);
      return { ok: true, deleted: this.#run('DELETE FROM blobs WHERE hash = ?', hash).changes > 0 };
    }));
  }
  listBlobs(device, after, limit, now = 0) {
    finite(now);
    return this.#guard(() => this.#tx(() => {
      this.#member(device, true);
      if (after !== '') this.#blobHash(after);
      if (!Number.isInteger(limit) || limit < 1 || limit > 1000) throw new ProtocolError('BAD_REQUEST', 'limit');
      const rows = this.#all('SELECT hash, length(body) AS size FROM blobs WHERE hash > ? ORDER BY hash LIMIT ?', after, limit + 1);
      return { ok: true, blobs: rows.slice(0, limit).map((r) => ({ hash: r.hash, bytes: r.size })), more: rows.length > limit };
    }, { writable: false }));
  }
  // The host's room for files, in bytes (Infinity: no limit). Not a protocol call.
  setBlobQuota(bytes, now = 0) {
    return this.#guard(() => this.#tx(() => {
      if (bytes === Infinity) this.#run("DELETE FROM hub_meta WHERE key = 'blob_quota'");
      else this.#run("INSERT INTO hub_meta (key, value) VALUES ('blob_quota', ?) ON CONFLICT (key) DO UPDATE SET value = excluded.value", String(bytes));
      return { ok: true };
    }));
  }

  ack(device, seq, now = 0) {
    return this.#guard(() => this.#tx(() => {
      this.#member(device);
      if (!Number.isSafeInteger(seq) || seq < 0 || seq > this.#state().head) throw new ProtocolError('BAD_REQUEST', 'ack beyond head');
      const acked = this.#get('INSERT INTO acks (device, seq) VALUES (?, ?) ON CONFLICT (device) DO UPDATE SET seq = MAX(seq, excluded.seq) RETURNING seq', device, seq).seq;
      this.#touch(device, now);
      return { ok: true, acked };
    }));
  }

  // Order of checks (8.4): structure, vault, author, signature, upTo <= head, keyEpoch = current, older than the stored one, then that
  // the snapshot covers the epoch start and its membershipIndex is the number of membership records at seq <= upTo.
  putSnapshot(snapshot, now = 0) {
    return this.#guard(() => {
      checkSnapshot(snapshot);
      return this.#tx(() => {
        const answer = this.#putSnapshot(snapshot, now, this.#chain);
        if (answer.stored) this.#checkBootstrap(this.#chain);
        return answer;
      });
    });
  }

  #putSnapshot(snapshot, now, chain) {
    if (!chain) throw new ProtocolError('NOT_FOUND', 'no vault');
    if (snapshot.vault !== chain.vault) throw new ProtocolError('UNAUTHORIZED', 'wrong vault');
    const member = this.#member(snapshot.device, true, chain);
    if (!verifySnapshot(snapshot, member.publicKey)) throw new ProtocolError('BAD_SIGNATURE', 'snapshot signature');
    const { head, epochStart } = this.#state();
    if (snapshot.upTo > head) throw new ProtocolError('BAD_REQUEST', 'snapshot beyond the journal');
    if (snapshot.keyEpoch !== chain.epoch) return fail('EPOCH_STALE', { epoch: chain.epoch });
    const stored = this.#snapshotRow();
    if (stored && snapshot.upTo <= stored.upTo) { this.#touch(snapshot.device, now); return { ok: true, stored: false }; }
    if (snapshot.upTo < epochStart) throw new ProtocolError('BAD_REQUEST', 'snapshot does not cover the start of the key epoch');
    if (snapshot.membershipIndex !== this.#get('SELECT COUNT(*) AS n FROM records WHERE seq <= ?', snapshot.upTo).n) throw new ProtocolError('BAD_REQUEST', 'membershipIndex is not the count of records at or before upTo');
    // the author must have been an ordinary member when the snapshot was taken (the backup bundle is cut at that point), as well as now
    const atCheckpointChain = verifyChain(this.#all('SELECT body FROM records WHERE idx <= ? ORDER BY idx', snapshot.membershipIndex).map((r) => unjson(r.body)));
    const atCheckpoint = atCheckpointChain.members.get(snapshot.device);
    if (!atCheckpoint || !atCheckpoint.active || atCheckpoint.role !== 'member') throw new ProtocolError('UNAUTHORIZED', 'the author was not an ordinary member at the checkpoint');
    // the counters are the last deviceSeq of every device that is ACTIVE at the checkpoint (a revoked device can no longer write, so its counter is
    // not needed): the stored snapshot's counters plus the journal after it, restricted to those devices
    const active = new Set([...atCheckpointChain.members].filter(([, m]) => m.active).map(([d]) => d));
    for (const d of Object.keys(snapshot.deviceSeqs)) if (!active.has(d)) throw new ProtocolError('BAD_SNAPSHOT', 'a counter for a device that is not active at the checkpoint');
    let floor = stored?.minReaderVersion ?? 2;
    const expected = new Map(stored ? Object.entries(unjson(stored.deviceSeqs)) : []);
    for (const row of this.#all("SELECT device, MAX(device_seq) AS n, MAX(min_reader) AS floor FROM journal WHERE kind = 'op' AND seq > ? AND seq <= ? GROUP BY device", stored?.upTo ?? 0, snapshot.upTo)) {
      expected.set(row.device, Math.max(expected.get(row.device) ?? 0, row.n));
      floor = Math.max(floor, row.floor);
    }
    for (const d of [...expected.keys()]) if (!active.has(d)) expected.delete(d);
    if (snapshot.minReaderVersion < floor) throw new ProtocolError('BAD_SNAPSHOT', 'minReaderVersion understates what the covered journal needs');
    const given = snapshot.deviceSeqs;
    if (expected.size !== Object.keys(given).length || [...expected].some(([d, n]) => given[d] !== n)) throw new ProtocolError('BAD_SNAPSHOT', 'deviceSeqs are not the counters at upTo');
    this.#run('INSERT OR REPLACE INTO snapshot (id, up_to, key_epoch, membership_index, device_seqs, min_reader_version, body) VALUES (1, ?, ?, ?, ?, ?, ?)',
      snapshot.upTo, snapshot.keyEpoch, snapshot.membershipIndex, encode(snapshot.deviceSeqs), snapshot.minReaderVersion, this.#encodeSnapshot(snapshot));
    this.#touch(snapshot.device, now); // liveness is recorded for a snapshot that was acknowledged, not for one that was refused
    return { ok: true, stored: true };
  }

  compact(now = 0) {
    return this.#guard(() => this.#tx(() => {
      // The reference Hub has no answer for a Hub without a vault (it fails on a null chain); the C++ Hub answers NOT_FOUND, as every other call does.
      if (!this.#chain) throw new ProtocolError('NOT_FOUND', 'no vault');
      finite(now);
      const seenAt = new Map(this.#all('SELECT device, at FROM last_seen').map((r) => [r.device, r.at]));
      const acked = new Map(this.#all('SELECT device, seq FROM acks').map((r) => [r.device, r.seq]));
      const stale = [], fresh = [];
      for (const [device, m] of this.#chain.members) {
        if (!m.active || m.role !== 'member') continue; // the Recovery Kit holder is not a live device and never holds compaction back
        (now - (seenAt.get(device) ?? 0) > STALE_DAYS * DAY ? stale : fresh).push(device);
      }
      let { compactedThrough } = this.#state();
      const snapshot = this.#snapshotRow();
      if (snapshot) {
        const through = Math.min(snapshot.upTo, ...fresh.map((d) => acked.get(d) ?? 0));
        if (through > compactedThrough) {
          this.#run("DELETE FROM journal WHERE kind = 'op' AND seq <= ?", through); // the receipts of those ops go with them (ON DELETE CASCADE)
          this.#run('UPDATE hub_state SET compacted_through = ? WHERE id = 1', through);
          compactedThrough = through;
        }
      }
      return { ok: true, compactedThrough, stale: stale.sort() };
    }));
  }

  bootstrap(device, now = 0) {
    return this.#guard(() => this.#tx(() => {
      this.#member(device);
      this.#touch(device, now);
      const { head, compactedThrough } = this.#state();
      const snapshotBody = this.#get('SELECT up_to AS upTo, body FROM snapshot WHERE id = 1');
      // `after`: where the tail starts. With a snapshot the state already contains everything up to snapshot.upTo, even when compaction lags behind it.
      return {
        ok: true, epoch: this.#chain.epoch, head, compactedThrough, after: snapshotBody ? snapshotBody.upTo : compactedThrough,
        membership: this.#all('SELECT body FROM records ORDER BY idx').map((r) => unjson(r.body)),
        wraps: this.#all('SELECT epoch, wrap FROM wraps WHERE device = ? ORDER BY epoch, id', device).map((w) => ({ epoch: w.epoch, wrap: w.wrap })),
        snapshot: snapshotBody ? unjson(snapshotBody.body) : null,
      };
    }, { writable: false }));
  }

  // GET /v2/handover (SPEC 8.9). This Hub is never moved from or to in the first release (a move is made between desktop Hubs), so it keeps no hub.move
  // records and answers an empty list with its whole chain; the transport answers 404 NOT_FOUND to /v2/hub/move/* (there is no such path here).
  handover(device, now = 0) {
    return this.#guard(() => this.#tx(() => {
      this.#member(device, true);
      this.#touch(device, now);
      return { ok: true, moves: [], membership: this.#all('SELECT body FROM records ORDER BY idx').map((r) => unjson(r.body)) };
    }, { writable: false }));
  }

  // Transport adapters verify the device proof and supply locally pinned authority keys.
  // The storage call and all writer checks take the same SQLite transaction.
  hostingMemberForAuthentication(device) {
    return this.#guard(() => this.#transaction(() => this.#hosting.stagingMember(device)));
  }

  // Crescent Cloud's booking of a move home, by the accounts service (packages/cloud/cloud.mjs, prepareTransfer).
  hostingBook({ vault, moveId, member, destination }) {
    return this.#guard(() => this.#tx(() => {
      if (!this.#chain || this.#chain.vault !== vault) return fail('NOT_FOUND');
      this.#member(member, true);
      return this.#hosting.book({ moveId, member, destination });
    }, { writable: false }));
  }

  // The booked move home, with the authority phase and head that decide what its member may do while the vault is lapsed.
  hostingBooking() {
    return this.#guard(() => this.#transaction(() => ({ booking: this.#hosting.booking(),
      phase: this.#hosting.state()?.phase ?? 'active', head: this.#state().head })));
  }

  // A pause past its deadline closes (reason stalled), in a transaction of its own so that a refused call cannot roll
  // it back. hostingTransfer runs it first, at the call's own time. A caller that wraps several calls in one transaction
  // runs it itself at that same time and commits it even when the call is refused (packages/cloud/cloud.mjs).
  hostingExpire(hubKey, now = 0) {
    return this.#guard(() => this.#tx(() => this.#hosting.expire({ now, authorityKey: hubKey }), { writable: false }));
  }

  // context: hubKey, this Hub's transport key pair; peerKey, the other side's pinned transport key; device, the
  // authenticated member; previous, for a Hub without the vault, the receipt chain it continues; admit, the destination's
  // admission (seats, storage); booked, the source pauses only the booked move home (hostingBook). vault is the vault
  // named, for the refusals (refuse, resume, discard).
  hostingTransfer(operation, input, context = {}, now = 0) {
    if (context.hubKey && ['status', 'pause', 'switch', 'resume'].includes(operation)) {
      const expired = this.hostingExpire(context.hubKey, now);
      if (!expired.ok) return expired;
    }
    return this.#guard(() => this.#tx((ctx) => {
      const { hubKey, peerKey, device, previous, admit, vault, booked, room } = context;
      const parts = { authorityKey: hubKey, device, previous, admit, now };
      const history = () => this.#all('SELECT body FROM records ORDER BY idx').map((row) => unjson(row.body));
      const checkpoint = () => {
        const row = this.#get('SELECT body FROM snapshot WHERE id = 1');
        return row && unjson(row.body);
      };
      const head = this.#state().head;
      const install = (membership, snapshot) => this.#replaceHostingCheckpoint(ctx, membership, snapshot, now);
      switch (operation) {
        case 'status': {
          // The member of a staged upload, or of a move home being received or installed, sees it before (or without) a
          // chain of its own here, also after a restart.
          const state = this.#hosting.state();
          const pending = state?.phase === 'staged' ? state.offer.payload.member
            : state?.phase === 'receiving' ? state.member : state?.phase === 'ready' ? state.intent.payload.member : null;
          if (pending !== device) this.#member(device, true);
          return { ok: true, state, head };
        }
        // An upload's source.
        case 'freeze':
          this.#member(device, true);
          return this.#hosting.freeze({ ...parts, intent: input.intent, destination: peerKey,
            membership: history(), checkpoint: checkpoint(), head });
        case 'complete':
          this.#member(device, true);
          return this.#hosting.complete({ ...parts, receipt: input.receipt, destination: peerKey, membership: history() });
        case 'abort':
          this.#member(device, true);
          return this.#hosting.abort({ ...parts, refusal: input.refusal, destination: peerKey, vault: this.#chain?.vault });
        // An upload's destination.
        case 'preflight':
          if (this.#hosting.state()?.phase === 'active') this.#member(device, true);
          return this.#hosting.preflight({ ...parts, intent: input.intent, membership: input.membership,
            checkpoint: input.checkpoint, knownMembership: history(), source: peerKey, head });
        case 'prepare':
          if (this.#hosting.state()?.phase === 'active') this.#member(device, true);
          return this.#hosting.prepare({ ...parts, offer: input.offer, membership: input.membership,
            checkpoint: input.checkpoint, knownMembership: history(), source: peerKey, head });
        case 'stage':
          return this.#hosting.stage({ device, moveId: input.moveId, hash: input.hash, bytes: input.bytes, room });
        case 'unstage':
          return this.#hosting.unstage({ device, moveId: input.moveId, hash: input.hash });
        case 'activate':
          if (this.#hosting.state()?.phase === 'active') this.#member(device, true);
          return this.#hosting.activate({ ...parts, moveId: input.moveId, source: peerKey, install });
        case 'refuse':
          if (!this.#names(vault, input.moveId)) return fail('NOT_FOUND');
          return this.#hosting.refuse({ moveId: input.moveId, vault, authorityKey: hubKey });
        // A move home's source.
        case 'pause':
          this.#member(device, true);
          return this.#hosting.pause({ ...parts, intent: input.intent, destination: peerKey,
            membership: history(), checkpoint: checkpoint(), head, booked: booked === true });
        case 'switch':
          return this.#hosting.switch({ ready: input.ready, authorityKey: hubKey, destination: peerKey, membership: history() });
        case 'resume':
          if (!this.#names(vault, input.moveId)) return fail('NOT_FOUND');
          return this.#hosting.resume({ moveId: input.moveId, vault, authorityKey: hubKey });
        // A move home's destination. A former Hub follows the receipts made since its own first, a batch at a time.
        case 'follow':
          return this.#hosting.follow({ receipts: input.receipts, membership: input.membership, knownMembership: history(), head });
        case 'receive':
          return this.#hosting.receive({ ...parts, moveId: input.moveId, source: peerKey, head, receipts: input.receipts,
            membership: input.membership, knownMembership: history() });
        case 'ready':
          return this.#hosting.ready({ ...parts, intent: input.intent, membership: input.membership,
            checkpoint: input.checkpoint, knownMembership: history(), head, install });
        case 'open':
          return this.#hosting.open({ ...parts, receipt: input.receipt, membership: history() });
        case 'discard':
          return this.#hosting.discard({ device, moveId: input.moveId, refusal: input.refusal, vault, wipe: () => {
            this.#db.exec(`DELETE FROM journal; DELETE FROM wraps; DELETE FROM records; DELETE FROM snapshot;
              DELETE FROM counters; DELETE FROM acks; DELETE FROM last_seen; DELETE FROM blobs;`);
            this.#run('UPDATE hub_state SET head = 0, compacted_through = 0, epoch_start = 0 WHERE id = 1');
            ctx.chain = null;
          } });
        default:
          return fail('BAD_REQUEST');
      }
    }, { writable: false }));
  }

  // Whether a refusal may name this vault. A move id that ended here (refused or committed) is of the vault its stored
  // refusal or receipt names, whatever this Hub holds or books now: a retried stop is answered its outcome only when it
  // names that vault. An open or unknown move id may name the vault this Hub holds, books, stages or pauses (any vault
  // while it holds none).
  #names(vault, moveId) {
    const ended = this.#hosting.endedVault(moveId);
    if (ended !== null) return vault === ended;
    const state = this.#hosting.state();
    const held = this.#chain?.vault ?? state?.offer?.payload.vault ?? state?.intent?.payload.vault ??
      this.#hosting.booking()?.vault;
    return typeof vault === 'string' && (!held || held === vault);
  }

  // Hosted object storage promotes its immutable manifest in the enclosing transaction.
  installHostingCheckpoint({ membership, snapshot }, now) {
    return this.#guard(() => this.#tx((ctx) => {
      if (this.#hosting.state()?.phase !== 'staged') return fail('MOVE_IN_PROGRESS');
      return this.#replaceHostingCheckpoint(ctx, membership, snapshot, now);
    }, { writable: false }));
  }

  #replaceHostingCheckpoint(ctx, membership, snapshot, now) {
    this.#db.exec(`DELETE FROM journal; DELETE FROM wraps; DELETE FROM records;
      DELETE FROM snapshot; DELETE FROM counters; DELETE FROM acks; DELETE FROM last_seen; DELETE FROM blobs;`);
    return this.#seed(ctx, membership, snapshot, now);
  }

  // Starts a Hub from a backup bundle's checkpoint: the membership chain AS OF the snapshot (its length is snapshot.membershipIndex) and the
  // snapshot, written by an ordinary member of that chain. Everything is checked before anything is stored.
  seed({ membership, snapshot }, now = 0) {
    return this.#guard(() => this.#tx((ctx) => {
      if (this.#chain) throw new ProtocolError('BAD_MEMBERSHIP', 'vault exists');
      // As for createVault: an upload's booking (its preflight) holds this Hub for that vault, and its source may be frozen
      // for it already, waiting for the refusal that names it.
      if (this.#hosting.booking()) return fail('MOVE_IN_PROGRESS');
      return this.#seed(ctx, membership, snapshot, now);
    }));
  }

  #seed(ctx, membership, snapshot, now) {
    checkSnapshot(snapshot);
    if (!Array.isArray(membership)) throw new ProtocolError('BAD_MEMBERSHIP', 'membership');
    const chain = verifyChain(membership);
    const author = chain.members.get(snapshot.device);
    if (!author || !author.active || author.role !== 'member') throw new ProtocolError('UNAUTHORIZED', 'snapshot author');
    if (snapshot.vault !== chain.vault || !verifySnapshot(snapshot, author.publicKey)) throw new ProtocolError('BAD_SIGNATURE', 'snapshot signature');
    if (snapshot.membershipIndex !== chain.index || snapshot.keyEpoch !== chain.epoch) throw new ProtocolError('BAD_REQUEST', 'the chain must end where the snapshot was taken');
    for (const d of Object.keys(snapshot.deviceSeqs)) if (!chain.members.get(d)?.active) throw new ProtocolError('BAD_SNAPSHOT', 'a counter for a device that is not active at the checkpoint');
    for (const r of membership) {
      this.#run('INSERT INTO records (idx, seq, type, body) VALUES (?, 0, ?, ?)', r.index, r.type, encode(r));
      this.#indexWraps(r);
    }
    this.#run('UPDATE hub_state SET head = ?, compacted_through = ?, epoch_start = 0 WHERE id = 1', snapshot.upTo, snapshot.upTo);
    this.#run('INSERT INTO snapshot (id, up_to, key_epoch, membership_index, device_seqs, min_reader_version, body) VALUES (1, ?, ?, ?, ?, ?, ?)',
      snapshot.upTo, snapshot.keyEpoch, snapshot.membershipIndex, encode(snapshot.deviceSeqs), snapshot.minReaderVersion, this.#encodeSnapshot(snapshot));
    for (const [d, n] of Object.entries(snapshot.deviceSeqs)) this.#run('INSERT INTO counters (device, last_seq) VALUES (?, ?)', d, n);
    for (const d of chain.members.keys()) this.#touch(d, now);
    this.#checkBootstrap(chain);
    ctx.chain = chain;
    return { ok: true, head: snapshot.upTo, epoch: chain.epoch };
  }
}
