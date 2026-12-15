// Copyright 2026 Crescent Authors. MIT License.
// The vault's one alarm and its queue of R2 objects to reclaim (objects.mjs), on the vault's real SQLite schema
// (journal.mjs over node:sqlite) with a fake alarm and bucket. worker.test.mjs drives the same code on local workerd.
import assert from 'node:assert/strict';
import { DatabaseSync } from 'node:sqlite';
import test from 'node:test';
import { createHash } from 'node:crypto';
import { encode } from '../../protocol/src/cjson.mjs';
import { commands, seal, snapshotOf, world } from '../../protocol/scripts/vectors/world.mjs';
import { openJournal } from './journal.mjs';
import { recordRetirement, VaultObjects } from './objects.mjs';

function memoryStorage() {
  const db = new DatabaseSync(':memory:');
  return {
    sql: {
      exec(sql, ...args) {
        if (!args.length && sql.trim().replace(/;$/, '').includes(';')) {
          db.exec(sql);
          return { toArray: () => [], rowsWritten: 0 };
        }
        const rows = db.prepare(sql).all(...args);
        const { written } = db.prepare('SELECT changes() AS written').get();
        return { toArray: () => rows, rowsWritten: written };
      },
    },
    transactionSync(call) {
      db.exec('BEGIN');
      try {
        const result = call();
        db.exec('COMMIT');
        return result;
      } catch (error) {
        db.exec('ROLLBACK');
        throw error;
      }
    },
  };
}

// stored: the R2 objects the fake bucket holds, listed by key. failAlarmWrites: how many alarm writes fail first. Each
// alarm read and write takes a turn of the event loop, as the provider's do. onDelete runs at each delete call of the
// bucket, before it fails or succeeds (a test clock that a deletion moves on).
function objects({ alarm = null, failing = new Set(), stored = [], failAlarmWrites = 0, onDelete = () => {} } = {}) {
  const store = openJournal(memoryStorage(), () => '{}');
  const deleted = [];
  const clock = { alarm, writes: 0, failAlarmWrites };
  const turn = () => new Promise((resolve) => setImmediate(resolve));
  const ctx = {
    id: { toString: () => 'vault-object' },
    storage: {
      getAlarm: async () => { await turn(); return clock.alarm; },
      setAlarm: async (at) => {
        await turn();
        clock.writes++;
        if (clock.failAlarmWrites > 0) {
          clock.failAlarmWrites--;
          throw new Error('alarm write failed');
        }
        clock.alarm = at;
      },
      sync: async () => {},
    },
  };
  const held = new Set(stored);
  const calls = { delete: 0 };
  const bucket = {
    async delete(keys) {
      calls.delete++;
      onDelete();
      const list = [].concat(keys);
      if (list.some((key) => failing.has(key))) throw new Error('R2 delete failed');
      deleted.push(...list);
      for (const key of list) held.delete(key);
    },
    async list({ prefix = '', limit = 1000, startAfter = '' } = {}) {
      const matching = [...held].filter((key) => key.startsWith(prefix) && key > startAfter).sort();
      return { objects: matching.slice(0, limit).map((key) => ({ key })), truncated: matching.length > limit };
    },
  };
  const queued = () => store.query('SELECT object FROM collect_object ORDER BY rowid').map((row) => row.object);
  return { store, clock, deleted, held, queued, calls, ctx, bucket, vault: new VaultObjects(ctx, bucket, store) };
}

test('a queued deletion advances an alarm set for later, and never delays an earlier one', async () => {
  const later = Date.now() + 400 * 24 * 60 * 60 * 1000;
  const { vault, clock } = objects({ alarm: later });
  // A paused move home's deadline, or another task, armed the vault's one alarm far ahead. A file deletion
  // needs reclamation within GC_DELAY_MS: the alarm comes forward.
  const before = Date.now();
  await vault.schedule();
  assert.ok(clock.alarm >= before + 60_000 && clock.alarm <= Date.now() + 60_000, 'reclamation is due within a minute');
  const reclaim = clock.alarm;
  await vault.arm(later);
  assert.equal(clock.alarm, reclaim, 'a later task leaves the earlier alarm');
  await vault.arm(reclaim - 5_000);
  assert.equal(clock.alarm, reclaim - 5_000);
});

test('while the alarm fires, the alarm that fired is spent and the earliest task armed next wins', async () => {
  const now = Date.now();
  // The provider may still report the alarm that is firing: it must not hold back what the handler arms.
  const { vault, clock } = objects({ alarm: now - 1 });
  await vault.firing(async () => {
    await vault.arm(now + 10_000);
    assert.equal(clock.alarm, now + 10_000);
    await vault.arm(now + 3_000);
    await vault.arm(now + 20_000);
  });
  assert.equal(clock.alarm, now + 3_000);
  // Outside the handler an alarm set for later is advanced, and one set for earlier stays.
  await vault.arm(now + 1_000);
  assert.equal(clock.alarm, now + 1_000);
  await vault.arm(now + 2_000);
  assert.equal(clock.alarm, now + 1_000);
});

test('objects whose deletion keeps failing, more than a batch of them, never hold back the ones queued after them', async () => {
  const failing = new Set(Array.from({ length: 40 }, (_, i) => 'vault-object/stuck-' + String(i).padStart(2, '0')));
  const { store, vault, deleted, queued, clock } = objects({ failing });
  for (const key of failing) store.query('INSERT INTO collect_object VALUES (?)', key);
  store.query('INSERT INTO collect_object VALUES (?)', 'vault-object/reclaimable');
  for (let pass = 0; pass < 3 && !deleted.length; pass++) {
    clock.alarm = null;
    await vault.collect();
    // Every pass that left something queued arms the next one.
    assert.notEqual(clock.alarm, null, 'pass ' + pass);
  }
  assert.deepEqual(deleted, ['vault-object/reclaimable']);
  assert.deepEqual(new Set(queued()), failing);
  // The stuck objects stay queued and are tried again; once they can be deleted they go.
  failing.clear();
  for (let pass = 0; pass < 3 && queued().length; pass++) await vault.collect();
  assert.deepEqual(queued(), []);
  assert.equal(deleted.length, 41);
});

test('an alarm write that fails while the alarm fires never keeps its retry from writing', async () => {
  const now = Date.now();
  const { vault, clock } = objects({ alarm: now - 1, failAlarmWrites: 1 });
  await vault.firing(async () => {
    // The next purge page is due in a second, and its write fails. The handler's fallback arms a minute later.
    await assert.rejects(vault.arm(now + 1_000), /alarm write failed/);
    await vault.arm(now + 60_000);
  });
  assert.equal(clock.writes, 2);
  assert.equal(clock.alarm, now + 60_000);
});

test('two tasks arming at once, outside the alarm, keep the earlier of their times in either order', async () => {
  const now = Date.now();
  for (const order of [[5_000, 9_000], [9_000, 5_000]]) {
    const { vault, clock } = objects();
    await Promise.all(order.map((delay) => vault.arm(now + delay)));
    assert.equal(clock.alarm, now + 5_000, order.join(' then '));
  }
});

test('a retired hosting\'s purge passes over R2 objects it cannot delete, page by page, and ends only on an empty pass', async () => {
  // More objects that cannot be deleted than one page holds, listed before the rest.
  const stuck = Array.from({ length: 40 }, (_, i) => 'vault-object/aaa-stuck-' + String(i).padStart(2, '0'));
  const rest = Array.from({ length: 30 }, (_, i) => 'vault-object/obj-' + String(i).padStart(3, '0'));
  const failing = new Set(stuck);
  const { store, vault, held } = objects({ failing, stored: [...stuck, ...rest, 'another-vault/kept'] });
  store.query("INSERT INTO hosted_retirement (id, account_hash, generation, replay_until, retired_at) VALUES (1, 'a', 1, 0, 0)");
  const due = [];
  for (let page = 0; page < 3; page++) due.push(await vault.purge(0));
  // Each page goes on from where the last one stopped, so the objects after the stuck ones go within one pass, which
  // ends with a wait of a minute because some failed. The answer is when the next page is due.
  assert.deepEqual(due, [1_000, 1_000, 60_000]);
  assert.deepEqual([...held].sort(), ['another-vault/kept', ...stuck]);
  // The next pass starts over from the first key, a minute later.
  assert.deepEqual([await vault.purge(60_000), await vault.purge(60_000)], [61_000, 120_000]);
  // Once they can be deleted they go; only a pass that finds nothing ends the purge.
  failing.clear();
  assert.deepEqual([await vault.purge(120_000), await vault.purge(120_000), await vault.purge(120_000)], [121_000, 121_000, null]);
  assert.deepEqual([...held], ['another-vault/kept']);
  assert.deepEqual({ ...store.one('SELECT purge_after, purge_failed, purge_not_before FROM hosted_retirement WHERE id = 1') },
    { purge_after: '', purge_failed: 0, purge_not_before: 0 });
});

test('a failed purge pass keeps its minute: an earlier alarm for another task, or a restart, only waits (re-review N5)', async () => {
  const failing = new Set(['vault-object/aaa-stuck']);
  const { store, vault, held, calls, clock, ctx, bucket } = objects({ failing, stored: ['vault-object/aaa-stuck', 'vault-object/obj'] });
  store.query("INSERT INTO hosted_retirement (id, account_hash, generation, replay_until, retired_at) VALUES (1, 'a', 1, 0, 0)");
  // A pass at 1 s: the batch fails, the stuck object fails alone, the other goes. The next pass is due at 61 s.
  assert.equal(await vault.purge(1_000), 61_000);
  assert.deepEqual([...held], ['vault-object/aaa-stuck']);
  const tried = calls.delete;
  // A booking answered RETIREMENT_PENDING, or a retried retirement, arms the alarm a second from now. The alarm finds
  // the purge not due, deletes nothing, and arms the time the pass is due.
  await vault.firing(async () => {
    const due = await vault.purge(1_100);
    assert.equal(due, 61_000);
    await vault.arm(due);
  });
  assert.equal(clock.alarm, 61_000);
  assert.equal(calls.delete, tried);
  // The same after a restart: the time is kept with the tombstone.
  const restarted = new VaultObjects(ctx, bucket, store);
  assert.equal(await restarted.purge(30_000), 61_000);
  assert.equal(calls.delete, tried);
  // At its time the pass starts over from the first key.
  failing.clear();
  assert.equal(await restarted.purge(61_000), 62_000);
  assert.deepEqual([...held], []);
  assert.equal(await restarted.purge(62_000), null);
});

// The second re-review of step 1 (review-notes/astra-rereview2-step1-pr370.md, R1 and R2).
const tombstone = (store) => ({ ...store.one(`SELECT generation, hub_key, purge_after, purge_failed, purge_not_before, cleared
  FROM hosted_retirement WHERE id = 1`) });

test('a failed purge pass waits its minute from when its last deletion settled, and the alarm is armed for that time (re-review 2 R1)', async () => {
  const failing = new Set(['vault-object/aaa-stuck']);
  // Each delete call of the bucket takes five seconds.
  let time = 1_000;
  const now = () => time;
  const { store, vault, calls, clock, ctx, bucket, held } = objects({ failing, stored: ['vault-object/aaa-stuck'],
    onDelete: () => { time += 5_000; } });
  recordRetirement(store, { accountHash: 'a', generation: 1, hubKey: 'key-1', now: 0 });
  // The last page starts at 1 s; its batch delete and the stuck object's own delete both fail, and settle at 11 s. The
  // next pass is due a minute after that, at 71 s, and that is both what is stored and what is answered.
  assert.equal(await vault.purge(now), 71_000);
  assert.equal(time, 11_000);
  assert.equal(tombstone(store).purge_not_before, 71_000);
  const tried = calls.delete;
  // A booking answered RETIREMENT_PENDING arms the alarm earlier, at 61 s, and the Durable Object restarted meanwhile:
  // the wake deletes nothing and arms the alarm for the stored time.
  time = 61_000;
  const restarted = new VaultObjects(ctx, bucket, store);
  await restarted.firing(async () => restarted.arm(await restarted.purge(now)));
  assert.equal(clock.alarm, 71_000);
  assert.equal(calls.delete, tried);
  // At that time the pass starts over and, the object deletable now, the purge ends.
  failing.clear();
  time = 71_000;
  assert.equal(await restarted.purge(now), 77_000);
  assert.deepEqual([...held], []);
  assert.equal(await restarted.purge(now), null);
});

test('retiring a booked next generation keeps the last retired hosting\'s unfinished purge: its place, failure and minute (re-review 2 R2)', async () => {
  // More objects than one page: the stuck one is on the first page.
  const failing = new Set(['vault-object/aaa-stuck']);
  const rest = Array.from({ length: 39 }, (_, i) => 'vault-object/obj-' + String(i).padStart(2, '0'));
  const { store, vault, calls, ctx, bucket, held } = objects({ failing, stored: ['vault-object/aaa-stuck', ...rest] });
  recordRetirement(store, { accountHash: 'a', generation: 1, hubKey: 'key-1', now: 0 });
  // Generation 1's purge, its first page at 1 s: a deletion failed, and the pass goes on after that page.
  assert.equal(await vault.purge(1_000), 2_000);
  const midway = { generation: 1, hub_key: 'key-1', purge_after: rest[30], purge_failed: 1, purge_not_before: 0, cleared: 0 };
  assert.deepEqual(tombstone(store), midway);
  // At 1.1 s the accounts service retires the booked generation 2 before it ever started. The objects are generation
  // 1's still: the purge keeps its place and its failure.
  recordRetirement(store, { accountHash: 'a', generation: 2, now: 1_100 });
  assert.deepEqual(tombstone(store), { ...midway, generation: 2 });
  // The retirement's wake a second later goes on from that place, and the pass ends a minute later because of the
  // failure on its first page.
  assert.equal(await vault.purge(2_100), 62_100);
  assert.deepEqual([...held], ['vault-object/aaa-stuck']);
  const tried = calls.delete;
  // Retiring generation 3 (booked next, not started) keeps that minute: a wake before it, also after a restart, waits.
  recordRetirement(store, { accountHash: 'a', generation: 3, now: 3_000 });
  assert.deepEqual(tombstone(store), { generation: 3, hub_key: 'key-1', purge_after: '', purge_failed: 0,
    purge_not_before: 62_100, cleared: 0 });
  assert.equal(await new VaultObjects(ctx, bucket, store).purge(4_000), 62_100);
  // A stale retry of an older generation changes nothing.
  recordRetirement(store, { accountHash: 'a', generation: 1, hubKey: 'key-1', now: 5_000 });
  assert.equal(tombstone(store).generation, 3);
  assert.equal(calls.delete, tried);
  // A hosting that was live and retires now starts its own purge from the first key.
  recordRetirement(store, { accountHash: 'a', generation: 4, hubKey: 'key-4', now: 6_000 });
  assert.deepEqual(tombstone(store), { generation: 4, hub_key: 'key-4', purge_after: '', purge_failed: 0, purge_not_before: 0,
    cleared: 0 });
});

// Fix round 2 of the stack review (review-notes/astra-recheck-stack-cd3b26d7.md), P2 "a rejected R2 read blocks the
// repair". A vault with its first three members on the real Hub (journal.mjs), whose fake bucket keeps what is put and
// rejects the body of each key in `rejecting` (arrayBuffer() fails) while new puts succeed. onPut runs after each put.
function hosted() {
  const w = world();
  const refs = new WeakMap();
  const store = openJournal(memoryStorage(), (snapshot) => {
    const ref = refs.get(snapshot);
    if (!ref) throw new Error('snapshot bytes were not staged');
    return JSON.stringify(ref);
  });
  const held = new Map();
  const rejecting = new Set();
  const hooks = { onPut: async () => {} };
  const bucket = {
    async put(key, bytes) {
      held.set(key, Buffer.from(bytes));
      await hooks.onPut(key);
    },
    async get(key) {
      const bytes = held.get(key);
      if (!bytes) return null;
      return {
        size: bytes.length,
        arrayBuffer: async () => {
          if (rejecting.has(key)) throw new Error('R2 read failed');
          return bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.length);
        },
      };
    },
  };
  const ctx = { id: { toString: () => 'vault-object' },
    storage: { getAlarm: async () => null, setAlarm: async () => {}, sync: async () => {} } };
  const vault = new VaultObjects(ctx, bucket, store);
  for (const record of [w.create, w.addRecovery, w.addPhone1]) {
    assert.equal((record.type === 'vault.create' ? store.hub.createVault(record, 0) : store.hub.appendMember(record, 0)).ok, true);
  }
  const queued = () => store.query('SELECT object FROM collect_object ORDER BY rowid').map((row) => row.object);
  return { w, refs, store, held, rejecting, hooks, vault, queued };
}

test('an exact checkpoint retry repairs a committed object whose R2 read is rejected, and never replaces a newer checkpoint', async () => {
  const { w, refs, store, held, rejecting, hooks, vault, queued } = hosted();
  const checkpoint = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'objects-rejected-read');
  const put = () => vault.checkpointWrite(checkpoint, refs, () => store.hub.putSnapshot(checkpoint, 0));
  assert.deepEqual(await put(), { ok: true, stored: true });
  const first = vault.checkpoint();
  assert.deepEqual(queued(), []);
  // Reading the committed object now always fails. The exact retry is acknowledged, and in the same transaction the
  // reference moves to the retry's copy (the same bytes) and the unreadable object is queued for reclamation.
  rejecting.add(first.object);
  await assert.rejects(vault.read(first), /R2 read failed/);
  assert.deepEqual(await put(), { ok: true, stored: false });
  const repaired = vault.checkpoint();
  assert.notEqual(repaired.object, first.object);
  assert.deepEqual(held.get(repaired.object), Buffer.from(encode(checkpoint)));
  assert.deepEqual(await vault.read(repaired), Buffer.from(encode(checkpoint)));
  assert.deepEqual(queued(), [first.object]);
  // The pointer is compared in that transaction: when a newer checkpoint is committed while the retry's copy is being
  // put, the retry replaces nothing and its copy stays queued.
  rejecting.add(repaired.object);
  const [command] = commands().d;
  const newer = snapshotOf(w, 'desktop', 4, 1, 3, { [w.k.desktop.device]: 1 }, [], 'objects-newer');
  const newerRef = { object: 'vault-object/newer/' + createHash('sha256').update(encode(newer)).digest('hex'),
    bytes: Buffer.byteLength(encode(newer)) };
  let staged = null;
  hooks.onPut = async (key) => {
    hooks.onPut = async () => {};
    staged = key;
    assert.equal(store.hub.append(seal(w, 'desktop', 1, 1, command), 0).seq, 4);
    refs.set(newer, newerRef);
    assert.deepEqual(store.hub.putSnapshot(newer, 0), { ok: true, stored: true });
  };
  assert.deepEqual(await put(), { ok: true, stored: false });
  assert.deepEqual(vault.checkpoint(), newerRef);
  assert.ok(staged && queued().includes(staged));
});

test('a put of a kept file whose R2 read is rejected replaces it with the put\'s bytes', async () => {
  const { store, held, rejecting, vault, queued } = hosted();
  const body = Buffer.from('sealed file bytes');
  const hash = createHash('sha256').update(body).digest('hex');
  const admit = () => null;
  assert.deepEqual(await vault.put(hash, body, admit), { ok: true, stored: true });
  const first = vault.manifest(hash);
  rejecting.add(first.object);
  assert.deepEqual(await vault.put(hash, body, admit), { ok: true, stored: true });
  const replaced = vault.manifest(hash);
  assert.notEqual(replaced.object, first.object);
  assert.deepEqual(held.get(replaced.object), body);
  assert.deepEqual(queued(), [first.object]);
  assert.equal(store.one('SELECT file_bytes FROM hosted_usage WHERE id = 1').file_bytes, body.length);
});
