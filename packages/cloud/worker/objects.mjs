// Copyright 2026 Crescent Authors. MIT License.
import { Buffer } from 'node:buffer';
import { randomBytes, sha256 } from '../../protocol/src/crypto.mjs';
import { checkSnapshot } from '../../protocol/src/envelope.mjs';
import { encode } from '../../protocol/src/cjson.mjs';
import { notePut } from './sweep.mjs';
import { fail } from './transport.mjs';

const hashOf = (bytes) => sha256(bytes).toString('hex');
const GC_DELAY_MS = 60_000;
const GC_BATCH = 32;
// The next page of a retired hosting's purge.
const PURGE_PAGE_MS = 1_000;

// Object keys are immutable and unique within a vault. SQLite decides reachability and quota.
export class VaultObjects {
  #tail = Promise.resolve();

  constructor(ctx, bucket, store) {
    this.ctx = ctx;
    this.bucket = bucket;
    this.store = store;
  }

  // A reader can finish resolving a manifest/checkpoint reference before an object is reclaimed.
  run(call) {
    const result = this.#tail.then(call);
    this.#tail = result.catch(() => {});
    return result;
  }

  // The vault's one alarm serves every timed task: reclamation, the retired hosting's purge and a paused move home's
  // deadline (vault.mjs, alarm). Each task advances it to its own time when it is unset or later, so no task waits for a
  // later one. While the alarm handler runs (firing), the alarm that fired is spent: the handler arms the earliest of
  // what it finds due next. Changes to the alarm run one at a time, so two tasks arming at once cannot both read the
  // alarm unset and the later one overwrite the earlier; and only a deadline the provider accepted counts as set, so a
  // write that failed never keeps the retry that follows it from writing.
  #firing = null;
  #alarms = Promise.resolve();

  arm(at) {
    const result = this.#alarms.then(() => this.#arm(at));
    this.#alarms = result.catch(() => {});
    return result;
  }

  async #arm(at) {
    const { storage } = this.ctx;
    const firing = this.#firing;
    if (firing) {
      if (firing.at !== null && firing.at <= at) return;
      await storage.setAlarm(at);
      firing.at = at;
      return;
    }
    const current = await storage.getAlarm();
    if (current === null || current > at) await storage.setAlarm(at);
  }

  async firing(call) {
    this.#firing = { at: null };
    try {
      return await call();
    } finally {
      this.#firing = null;
    }
  }

  schedule() {
    return this.arm(Date.now() + GC_DELAY_MS);
  }

  objectPrefix(scope = '') {
    return this.ctx.id.toString() + '/' + scope;
  }

  async stage(bytes, hash = hashOf(bytes), scope = '') {
    const object = this.objectPrefix(scope) + randomBytes(16).toString('hex') + '/' + hash;
    // Schedule reclamation and commit the staging record before crossing the R2 boundary.
    await this.schedule();
    this.store.query('INSERT INTO collect_object VALUES (?)', object);
    await this.ctx.storage.sync();
    await this.bucket.put(object, bytes, { sha256: hash });
    return { object, bytes: bytes.length };
  }

  matches(entry, { hash, bytes }) {
    return entry?.size === bytes && entry.checksums?.sha256 && Buffer.from(entry.checksums.sha256).toString('hex') === hash;
  }

  async verify(ref, hash) {
    return this.matches(await this.bucket.head(ref.object), { hash, bytes: ref.bytes });
  }

  async *listObjects(scope) {
    let cursor;
    do {
      const page = await this.bucket.list({ prefix: this.objectPrefix(scope), cursor });
      yield* page.objects;
      if (page.truncated && !page.cursor) throw new Error('R2 listing made no progress');
      cursor = page.truncated ? page.cursor : undefined;
    } while (cursor);
  }

  async read({ object, bytes }) {
    const result = await this.bucket.get(object);
    if (!result || result.size !== bytes) return null;
    const payload = Buffer.from(await result.arrayBuffer());
    return object.endsWith('/' + hashOf(payload)) ? payload : null;
  }

  // Whether a kept object can be served, on the paths where a caller holding the same digest-checked bytes may replace
  // it: an exact retry of the committed checkpoint and a put of a file kept already. A read that R2 rejects counts as
  // unreadable there, so a key that keeps failing is replaced instead of failing every retry (UNAVAILABLE) forever.
  // Replacing an object that was only briefly unreadable costs one copy of the same bytes.
  async #readable(ref) {
    try {
      return Boolean(await this.read(ref));
    } catch {
      return false;
    }
  }

  checkpoint() {
    const row = this.store.one('SELECT body FROM snapshot WHERE id = 1');
    return row && JSON.parse(row.body);
  }

  // The exact checkpoint already committed (the same bytes: its object's name ends with their hash) is not stored again:
  // the Hub acknowledges it ({stored: false}) and the logical checkpoint stays as it is. If its stored object is missing
  // or unreadable (also when reading it throws), the retry's copy repairs it: in the transaction that acknowledges the
  // retry, the committed reference moves to the new object, as long as it still names the damaged one, and the damaged
  // one is queued for reclamation. Every reader of the checkpoint (bootstrap, GET /v2/snapshot, a move home's pause)
  // reads the repaired object then. A newer checkpoint committed meanwhile is never replaced.
  // repairOnly: `commit` never stores a checkpoint (a recovery's retry, vault.mjs #recovery): the bytes are staged only
  // when the committed checkpoint is this one and needs the repair; otherwise `commit` is answered as it is.
  async checkpointWrite(snapshot, refs, commit, { repairOnly = false } = {}) {
    checkSnapshot(snapshot);
    const bytes = Buffer.from(encode(snapshot));
    const hash = hashOf(bytes);
    const before = this.checkpoint();
    const committed = Boolean(before) && before.bytes === bytes.length && before.object.endsWith('/' + hash);
    const repair = committed && !await this.#readable(before);
    if (repairOnly && !repair) return this.store.atomic(commit);
    await this.schedule();
    const staged = await this.stage(bytes, hash);
    refs.set(snapshot, staged);
    try {
      return this.store.atomic(() => {
        const result = commit();
        if (!result.ok) return result;
        const current = this.checkpoint();
        if (current?.object === staged.object) {
          this.store.query('DELETE FROM collect_object WHERE object = ?', staged.object);
          if (before) this.store.query('INSERT OR IGNORE INTO collect_object VALUES (?)', before.object);
        } else if (repair && current?.object === before.object) {
          this.store.query('UPDATE snapshot SET body = ? WHERE id = 1', JSON.stringify(staged));
          this.store.query('DELETE FROM collect_object WHERE object = ?', staged.object);
          this.store.query('INSERT OR IGNORE INTO collect_object VALUES (?)', before.object);
        }
        return result;
      });
    } finally {
      refs.delete(snapshot);
    }
  }

  manifest(hash) {
    return this.store.one('SELECT bytes, object FROM file_manifest WHERE hash = ?', hash);
  }

  list(after, limit) {
    if ((after && !/^[a-f0-9]{64}$/.test(after)) || !Number.isSafeInteger(limit) || limit < 1 || limit > 1000) {
      return fail('BAD_REQUEST');
    }
    const rows = this.store.query('SELECT hash, bytes FROM file_manifest WHERE hash > ? ORDER BY hash LIMIT ?', after, limit + 1);
    return { ok: true, blobs: rows.slice(0, limit), more: rows.length > limit };
  }

  async put(hash, body, admit) {
    if (!body.length) return fail('BAD_REQUEST');
    if (hashOf(body) !== hash) return fail('BLOB_MISMATCH');
    const { store } = this;
    const before = this.manifest(hash);
    const denied = admit(before ? 0 : body.length);
    if (denied) return denied;
    // Every successful put, of a new file or one already kept, restarts the file's sweep notes (sweep.mjs).
    if (before && await this.#readable(before)) {
      return store.atomic(() => admit(0) ?? (notePut(store, hash, Date.now()), { ok: true, stored: false }));
    }
    const staged = await this.stage(body, hash);
    return store.atomic(() => {
      const refused = admit(before ? 0 : body.length);
      if (refused) return refused;
      if (before) {
        store.query('DELETE FROM file_manifest WHERE hash = ?', hash);
        store.query('INSERT INTO collect_object VALUES (?)', before.object);
      }
      store.query('INSERT INTO file_manifest VALUES (?, ?, ?)', hash, body.length, staged.object);
      store.query('DELETE FROM collect_object WHERE object = ?', staged.object);
      notePut(store, hash, Date.now());
      return { ok: true, stored: true };
    });
  }

  async delete(hash, admit) {
    const before = this.manifest(hash);
    if (before) await this.schedule();
    return this.store.atomic(() => {
      const denied = admit();
      if (denied) return denied;
      if (before) {
        this.store.query('DELETE FROM file_manifest WHERE hash = ?', hash);
        this.store.query('INSERT INTO collect_object VALUES (?)', before.object);
      }
      return { ok: true, deleted: Boolean(before) };
    });
  }

  // The queue rotates: a batch moves to its back before its deletion is tried, so objects whose deletion keeps failing
  // never hold back the ones queued after them. A batch that fails is tried one object at a time, so one object that
  // cannot be deleted does not fail the others it was batched with; what failed stays at the back for a later pass.
  async collect() {
    const pending = this.store.query('SELECT object FROM collect_object ORDER BY rowid LIMIT ?', GC_BATCH).map((r) => r.object);
    if (!pending.length) return;
    this.store.atomic(() => {
      for (const key of pending) {
        this.store.query('DELETE FROM collect_object WHERE object = ?', key);
        this.store.query('INSERT INTO collect_object VALUES (?)', key);
      }
    });
    let deleted = pending;
    try {
      await this.bucket.delete(pending);
    } catch {
      deleted = [];
      for (const key of pending) {
        try {
          await this.bucket.delete(key);
          deleted.push(key);
        } catch {
          // Tried again on a later pass.
        }
      }
    }
    this.store.atomic(() => {
      for (const key of deleted) this.store.query('DELETE FROM collect_object WHERE object = ?', key);
    });
    if (pending.length === GC_BATCH || deleted.length < pending.length) await this.schedule();
  }

  // A retired hosting's R2 objects (vault.mjs, alarm), a page at a time from where the last page stopped (the
  // tombstone's purge_after). A page whose batch deletion fails is deleted one object at a time, and what still fails is
  // passed over: the pass goes on with the next page, so one object that cannot be deleted holds back none after it.
  // A pass that reaches the end starts over from the first key, right away when it deleted everything it found and a
  // minute later when a deletion failed. That minute is kept (purge_not_before): an alarm another task armed earlier,
  // or a restart, finds the purge not due and only waits. Only a pass from the first key that finds nothing ends the
  // purge. Answers when the next page is due (ms since the epoch), the time the caller arms, or null once nothing is
  // left. `clock` (a function, or a fixed time) is read as the page starts and again once its last deletion settled:
  // the next page's second and a failed pass's minute count from then, however long the page took, and that one time
  // is both the one stored and the one answered.
  async purge(clock = Date.now) {
    const read = typeof clock === 'function' ? clock : () => clock;
    const position = this.store.one('SELECT purge_after, purge_failed, purge_not_before FROM hosted_retirement WHERE id = 1');
    if (read() < position.purge_not_before) return position.purge_not_before;
    const after = position.purge_after;
    const page = await this.bucket.list({ prefix: this.objectPrefix(), limit: GC_BATCH, ...(after ? { startAfter: after } : {}) });
    const keys = page.objects.map((object) => object.key);
    if (page.truncated && !keys.length) throw new Error('R2 listing made no progress');
    let failed = Boolean(position.purge_failed);
    if (keys.length) {
      try {
        await this.bucket.delete(keys);
      } catch {
        for (const key of keys) {
          try {
            await this.bucket.delete(key);
          } catch {
            failed = true;
          }
        }
      }
    }
    if (!page.truncated && !after && !keys.length) return null;
    const ended = !page.truncated;
    const due = read() + (ended && failed ? GC_DELAY_MS : PURGE_PAGE_MS);
    this.store.query('UPDATE hosted_retirement SET purge_after = ?, purge_failed = ?, purge_not_before = ? WHERE id = 1',
      ended ? '' : keys.at(-1), !ended && failed ? 1 : 0, ended && failed ? due : 0);
    return due;
  }
}

// Raises the tombstone (journal.mjs, hosted_retirement) to `generation`, in the caller's transaction. It only ever goes
// up: an older or equal generation changes nothing. `hubKey` is the transport key of a hosting that was live until now:
// its key, the receipt it leaves with and this time replace the tombstone's, and its purge starts from the first key.
// Without one (a booked next generation retired before it ever started) the R2 objects are still the last retired
// hosting's, so an unfinished purge of them keeps where it is, whether a deletion failed in its pass, and when its next
// pass is due. replay_until only goes up (replayFrom: when the retired hosting's own signed requests stop passing).
export function recordRetirement(store, { accountHash, generation, hubKey = null, receipt = null, replayFrom = 0, now }) {
  store.query(`INSERT INTO hosted_retirement (id, account_hash, generation, hub_key, receipt, replay_until, retired_at,
      cleared, purge_after, purge_failed, purge_not_before)
    VALUES (1, ?1, ?2, ?3, ?4, MAX(COALESCE((SELECT MAX(expires) FROM request_nonce), 0), ?6), ?7, 0, '', 0, 0)
    ON CONFLICT (id) DO UPDATE SET generation = excluded.generation,
      hub_key = CASE WHEN ?5 THEN excluded.hub_key ELSE hosted_retirement.hub_key END,
      receipt = CASE WHEN ?5 THEN excluded.receipt ELSE hosted_retirement.receipt END,
      retired_at = CASE WHEN ?5 THEN excluded.retired_at ELSE hosted_retirement.retired_at END,
      replay_until = MAX(hosted_retirement.replay_until, excluded.replay_until), cleared = 0,
      purge_after = CASE WHEN ?5 THEN '' ELSE hosted_retirement.purge_after END,
      purge_failed = CASE WHEN ?5 THEN 0 ELSE hosted_retirement.purge_failed END,
      purge_not_before = CASE WHEN ?5 THEN 0 ELSE hosted_retirement.purge_not_before END
    WHERE excluded.generation > hosted_retirement.generation`,
  accountHash, generation, hubKey, receipt ? encode(receipt) : null, hubKey ? 1 : 0, replayFrom, now);
}
