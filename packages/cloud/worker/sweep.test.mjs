// Copyright 2026 Crescent Authors. MIT License.
// The hosted sweep's decisions on the vault's real SQLite schema (journal.mjs over node:sqlite), with an injected clock.
// worker.test.mjs drives the same code through the signed routes on local workerd.
import assert from 'node:assert/strict';
import { DatabaseSync } from 'node:sqlite';
import test from 'node:test';
import { sha256 } from '../../protocol/src/crypto.mjs';
import { openJournal } from './journal.mjs';
import { readFileSync } from 'node:fs';
import {
  checkSweepReport, FILE_SWEEP_EVERY_MS, FILE_SWEEP_MAX_STEP_MS, FileSweep, MAX_SWEEP_HTTP, notePut, sweepStep,
  UNUSED_FILE_GRACE_MS,
} from './sweep.mjs';

const HOUR = 60 * 60 * 1000;
const DAY = 24 * HOUR;
const T0 = Date.UTC(2026, 11, 1);
const REPORTER = 'reporter-device';
const hashOf = (label) => sha256(Buffer.from(label)).toString('hex');

// The Durable Object storage calls journal.mjs makes, over an in-memory node:sqlite database.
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

function vault() {
  const store = openJournal(memoryStorage(), () => '{}');
  const sweep = new FileSweep(store);
  let objects = 0;
  const v = {
    store,
    sweep,
    // PUT /v2/blob: a new file, or one already kept (its note restarts either way).
    put(hash, now) {
      store.atomic(() => {
        if (!store.one('SELECT 1 FROM file_manifest WHERE hash = ?', hash))
          store.query('INSERT INTO file_manifest VALUES (?, ?, ?)', hash, 10, 'vault/object-' + objects++ + '/' + hash);
        notePut(store, hash, now);
        return { ok: true };
      });
    },
    // A file kept before notes existed.
    legacy(hash) {
      store.query('INSERT INTO file_manifest VALUES (?, ?, ?)', hash, 10, 'vault/legacy-' + objects++ + '/' + hash);
    },
    // DELETE /v2/blob.
    remove(hash) {
      store.query('DELETE FROM file_manifest WHERE hash = ?', hash);
    },
    head: () => store.one('SELECT head FROM hub_state WHERE id = 1').head,
    advance(entries) {
      store.query('UPDATE hub_state SET head = head + ? WHERE id = 1', entries);
    },
    compact() {
      store.query('UPDATE hub_state SET compacted_through = head WHERE id = 1');
    },
    // POST /v2/ack: what the reporter has applied (acknowledgements only grow).
    ack(seq, device = REPORTER) {
      store.query(`INSERT INTO acks (device, seq) VALUES (?, ?)
        ON CONFLICT (device) DO UPDATE SET seq = MAX(seq, excluded.seq)`, device, seq);
    },
    // POST /v2/sweep from a reporter level with the vault: `named` is what the tree names, and the report lists every
    // other stored file (unless `unnamed` says what to list). The reporter acknowledges `head` first unless `acked` is false.
    run(now, named, { touchedAll = false, head = v.head(), since = sweep.last().head, unnamed, acked = true } = {}) {
      const listed = unnamed ?? v.stored().filter((hash) => !named.includes(hash));
      if (acked) v.ack(head);
      return store.atomic(() => sweep.run({ since, head, unnamed: new Set(listed), touchedAll }, REPORTER, now));
    },
    stored: () => store.query('SELECT hash FROM file_manifest ORDER BY hash').map((row) => row.hash),
    note: (hash) => store.one('SELECT put_at, age_from, unnamed_from FROM file_note WHERE hash = ?', hash),
    collected: () => store.query('SELECT object FROM collect_object').map((row) => row.object),
  };
  return v;
}

// The desktop Hub's PlanBlobSweep (native/core/sync/hub.cc), line for line: the reference the hosted vault must match.
function planBlobSweep(notes, stored, named, now, previous, maxStep, grace) {
  const plan = { notes: new Map(), remove: [] };
  const step = previous <= 0 ? 0 : Math.max(0, Math.min(now - previous, maxStep));
  for (const hash of stored) {
    let note = { put: 0, age: 0, unnamedMs: 0, unnamed: false };
    const found = notes.get(hash);
    if (found) {
      note = { ...found };
      note.age += note.put > previous ? Math.max(0, Math.min(now - note.put, step)) : step;
      note.put = 0;
    }
    if (named.has(hash)) {
      note.unnamed = false;
      note.unnamedMs = 0;
    } else if (note.unnamed) {
      note.unnamedMs += step;
      if (note.unnamedMs >= grace && note.age >= grace) {
        plan.remove.push(hash);
        continue;
      }
    } else {
      note.unnamed = true;
      note.unnamedMs = 0;
    }
    plan.notes.set(hash, note);
  }
  return plan;
}

test('the constants are the desktop Hub\'s', () => {
  assert.equal(UNUSED_FILE_GRACE_MS, 30 * DAY);
  assert.equal(FILE_SWEEP_MAX_STEP_MS, 12 * HOUR);
  assert.equal(FILE_SWEEP_EVERY_MS, 6 * HOUR);
  assert.equal(sweepStep(0, T0), 0);
  assert.equal(sweepStep(T0, T0 - HOUR), 0);
  assert.equal(sweepStep(T0, T0 + 30 * DAY), 12 * HOUR);
});

test('a report is since, head, distinct 64-hex hashes and an optional touchedAll, nothing else', () => {
  const hash = hashOf('a'), other = hashOf('b');
  assert.deepEqual(checkSweepReport({ since: 1, head: 3, unnamed: [hash, other] }),
    { since: 1, head: 3, unnamed: new Set([hash, other]), touchedAll: false });
  assert.equal(checkSweepReport({ since: 0, head: 0, unnamed: [], touchedAll: true }).touchedAll, true);
  // A last sweep head past the journal's head is possible, so `since` may be past `head` (the vault then counts all named).
  assert.equal(checkSweepReport({ since: 5, head: 3, unnamed: [] }).since, 5);
  for (const bad of [null, [], { since: 0, head: -1, unnamed: [] }, { since: 0, head: 1.5, unnamed: [] },
    { since: 0, head: '3', unnamed: [] }, { since: 0, head: 3 }, { head: 3, unnamed: [] }, { since: -1, head: 3, unnamed: [] },
    { since: '0', head: 3, unnamed: [] }, { since: 0, head: 3, unnamed: [hash, hash] },
    { since: 0, head: 3, unnamed: [hash.toUpperCase()] }, { since: 0, head: 3, unnamed: [hash.slice(1)] },
    { since: 0, head: 3, unnamed: [7] }, { since: 0, head: 3, unnamed: {} }, { since: 0, head: 3, unnamed: [], touchedAll: 'yes' },
    { since: 0, head: 3, unnamed: [], extra: true }, { since: 0, head: 3, named: [] }])
    assert.throws(() => checkSweepReport(bad), { code: 'BAD_REQUEST' }, JSON.stringify(bad));
});

test('a named file stays; an unnamed one goes after 30 observed days unnamed and since its put, 120 sweeps of 6 hours', () => {
  const v = vault();
  const named = hashOf('named'), unused = hashOf('unused');
  v.put(named, T0);
  v.put(unused, T0);
  let now = T0 + HOUR;
  const first = v.run(now, [named]);
  assert.deepEqual(first, { ok: true, stored: 2, named: 1, unnamed: 1, deleted: 0, head: 0, allNamed: false });
  // The first sweep counts nothing; each one after counts 6 hours. The 120th later sweep has seen 720 hours.
  for (let sweep = 1; sweep < 120; sweep++) {
    now += FILE_SWEEP_EVERY_MS;
    assert.equal(v.run(now, [named]).deleted, 0, `sweep ${sweep}`);
  }
  assert.deepEqual(v.stored(), [named, unused].sort());
  const object = v.store.one('SELECT object FROM file_manifest WHERE hash = ?', unused).object;
  now += FILE_SWEEP_EVERY_MS;
  assert.deepEqual(v.run(now, [named]), { ok: true, stored: 2, named: 1, unnamed: 0, deleted: 1, head: 0, allNamed: false });
  assert.deepEqual(v.stored(), [named]);
  assert.equal(v.note(unused), undefined);
  assert.deepEqual(v.collected(), [object]);
  // A named file's note never needs a write once it is settled: only the sweep state row changes.
  assert.deepEqual({ ...v.note(named) }, { put_at: 0, age_from: 0, unnamed_from: null });
});

test('a month in one clock jump counts 12 hours, a clock set back counts nothing, and 30 days of sweeps are still needed', () => {
  const v = vault();
  const unused = hashOf('jump');
  v.put(unused, T0);
  v.run(T0 + HOUR, []);
  let now = T0 + HOUR + 30 * DAY;
  v.run(now, []);
  assert.equal(v.sweep.last().observed, 12 * HOUR);
  now -= 3 * DAY;  // set back: due at once, counts nothing
  assert.equal(v.run(now, []).deleted, 0);
  assert.equal(v.sweep.last().observed, 12 * HOUR);
  // (720 - 12) / 6 = 118 more sweeps of 6 hours.
  for (let sweep = 1; sweep < 118; sweep++) {
    now += FILE_SWEEP_EVERY_MS;
    assert.equal(v.run(now, []).deleted, 0, `sweep ${sweep}`);
  }
  now += FILE_SWEEP_EVERY_MS;
  assert.equal(v.run(now, []).deleted, 1);
});

test('a file named between two sweeps, or put again, starts its 30 days over', () => {
  const v = vault();
  const between = hashOf('named between sweeps'), again = hashOf('put again'), legacy = hashOf('kept before notes');
  v.put(between, T0);
  v.put(again, T0);
  v.legacy(legacy);
  let now = T0 + HOUR;
  v.run(now, []);
  for (let sweep = 0; sweep < 119; sweep++) {
    now += FILE_SWEEP_EVERY_MS;
    v.advance(1);
    // At the 100th, `between` is reported: a node named it in an entry since the last sweep, though none names it now.
    v.run(now, sweep === 99 ? [between] : []);
    if (sweep === 109) v.put(again, now + 4 * HOUR);
  }
  // 119 sweeps after the first: `legacy` was noted as put at the first, so it has not been unnamed for 720 hours yet.
  assert.deepEqual(v.stored(), [again, between, legacy].sort());
  now += FILE_SWEEP_EVERY_MS;
  assert.deepEqual(v.run(now, []), { ok: true, stored: 3, named: 0, unnamed: 2, deleted: 1, head: v.head(), allNamed: false });
  assert.deepEqual(v.stored(), [again, between].sort());
  // The put counted only the 2 hours after it in its sweep's 6-hour step, then 9 whole steps.
  const observed = v.sweep.last().observed;
  assert.equal(observed - v.note(again).age_from, 2 * HOUR + 9 * FILE_SWEEP_EVERY_MS);
  // Unnamed again from the sweep after the one it was reported named at: 19 steps ago.
  assert.equal(observed - v.note(between).unnamed_from, 19 * FILE_SWEEP_EVERY_MS);
});

test('touchedAll, or a last sweep head past the journal head, keeps every file named at that one sweep', () => {
  const v = vault();
  const file = hashOf('kept by doubt');
  v.put(file, T0);
  let now = T0 + HOUR;
  v.run(now, []);
  const unnamedSince = () => v.sweep.last().observed - v.note(file).unnamed_from;
  for (let sweep = 0; sweep < 10; sweep++) v.run(now += FILE_SWEEP_EVERY_MS, []);
  assert.equal(unnamedSince(), 10 * FILE_SWEEP_EVERY_MS);
  // The reporter lists the file, but says it cannot account for the entries since the last sweep.
  assert.deepEqual(v.run(now += FILE_SWEEP_EVERY_MS, [], { touchedAll: true, unnamed: [file] }),
    { ok: true, stored: 1, named: 1, unnamed: 0, deleted: 0, head: 0, allNamed: true });
  assert.equal(v.note(file).unnamed_from, null);
  v.run(now += FILE_SWEEP_EVERY_MS, []);
  assert.equal(unnamedSince(), 0);
  // A last sweep head past the journal's head: the entries it names are not the ones it was read at.
  v.store.query('UPDATE file_sweep SET head = 9');
  assert.equal(v.sweep.status(now).lastSweepHead, 9);
  assert.deepEqual(v.run(now += FILE_SWEEP_EVERY_MS, [], { since: 9, head: 0, unnamed: [file] }),
    { ok: true, stored: 1, named: 1, unnamed: 0, deleted: 0, head: 0, allNamed: true });
  assert.equal(v.note(file).unnamed_from, null);
  assert.equal(v.sweep.status(now).lastSweepHead, 0);
  assert.equal(v.run(now += FILE_SWEEP_EVERY_MS, []).allNamed, false);
  assert.equal(unnamedSince(), 0);
});

test('a compaction between two sweeps does not start a file\'s unnamed time over', () => {
  // Every /v2/ack and snapshot put compacts the journal. A file unnamed for 30 days on an active vault still goes.
  const v = vault();
  const unused = hashOf('unused on an active vault'), named = hashOf('named on an active vault');
  v.put(unused, T0);
  v.put(named, T0);
  let now = T0 + HOUR;
  v.run(now, [named]);
  for (let sweep = 0; sweep < 120; sweep++) {
    v.advance(2);
    v.compact();
    assert.ok(v.store.one('SELECT compacted_through FROM hub_state').compacted_through > v.sweep.last().head);
    const result = v.run(now += FILE_SWEEP_EVERY_MS, [named]);
    assert.equal(result.allNamed, false, `sweep ${sweep}`);
    assert.equal(result.deleted, sweep === 119 ? 1 : 0, `sweep ${sweep}`);
  }
  assert.deepEqual(v.stored(), [named]);
});

test('only a listed file can go: a file the report leaves out, or one put after the listing, is kept', () => {
  const v = vault();
  const listed = hashOf('listed'), forgotten = hashOf('left out'), late = hashOf('put after the listing'), ghost = hashOf('not stored');
  v.put(listed, T0);
  v.put(forgotten, T0);
  let now = T0 + HOUR;
  // Neither is named; the reporter lists only `listed` (and a hash the vault does not keep, which is ignored).
  assert.deepEqual(v.run(now, [], { unnamed: [listed, ghost] }),
    { ok: true, stored: 2, named: 1, unnamed: 1, deleted: 0, head: 0, allNamed: false });
  for (let sweep = 1; sweep <= 120; sweep++) {
    now += FILE_SWEEP_EVERY_MS;
    // `late` is put after the reporter listed the files (it lists what it read, without `late`).
    if (sweep === 60) v.put(late, now - HOUR);
    const result = v.run(now, [], { unnamed: [listed, ghost] });
    assert.equal(result.deleted, sweep === 120 ? 1 : 0, `sweep ${sweep}`);
  }
  assert.deepEqual(v.stored(), [forgotten, late].sort());
  assert.equal(v.note(forgotten).unnamed_from, null);
  assert.equal(v.note(late).unnamed_from, null);
  assert.equal(v.store.one('SELECT COUNT(*) AS n FROM file_note WHERE hash = ?', ghost).n, 0);
});

test('NOT_DUE, CHANGED and NOT_SYNCED refuse without writing; the status says what to read and when', () => {
  const v = vault();
  const file = hashOf('status');
  v.put(file, T0);
  v.advance(3);
  assert.deepEqual(v.sweep.status(T0), { ok: true, head: 3, compactedThrough: 0, lastSweepHead: 0, due: true, nextDueInMs: 0 });
  assert.deepEqual(v.sweep.status(T0, { moving: true }),
    { ok: true, head: 3, compactedThrough: 0, lastSweepHead: 0, due: false, nextDueInMs: 0, moving: true });
  assert.deepEqual(v.run(T0, [], { head: 2, acked: false }), { ok: false, error: 'CHANGED' });
  assert.deepEqual(v.run(T0, [], { since: 1, acked: false }), { ok: false, error: 'CHANGED' });
  // The reporter has acknowledged only 2 of 3 entries: its replica is not level with the head it reports.
  v.ack(2);
  assert.deepEqual(v.run(T0, [], { acked: false }), { ok: false, error: 'NOT_SYNCED' });
  // Another device's acknowledgement does not count for the reporter.
  v.ack(3, 'another-device');
  assert.deepEqual(v.run(T0, [], { acked: false }), { ok: false, error: 'NOT_SYNCED' });
  assert.equal(v.store.one('SELECT COUNT(*) AS n FROM file_sweep').n, 0);
  assert.equal(v.run(T0, []).ok, true);
  const before = { ...v.note(file) };
  assert.deepEqual(v.run(T0 + FILE_SWEEP_EVERY_MS - 1, []), { ok: false, error: 'NOT_DUE' });
  // A member that lost the race hears NOT_DUE, not CHANGED, even once the head has moved on.
  v.advance(1);
  assert.deepEqual(v.run(T0 + HOUR, [], { head: 3 }), { ok: false, error: 'NOT_DUE' });
  assert.deepEqual({ ...v.note(file) }, before);
  assert.deepEqual(v.sweep.status(T0 + HOUR), { ok: true, head: 4, compactedThrough: 0, lastSweepHead: 3, due: false, nextDueInMs: 5 * HOUR });
  assert.equal(v.sweep.status(T0 + FILE_SWEEP_EVERY_MS).due, true);
  assert.deepEqual(v.run(T0 + FILE_SWEEP_EVERY_MS, [], { head: 3, acked: false }), { ok: false, error: 'CHANGED' });
  assert.deepEqual(v.run(T0 + FILE_SWEEP_EVERY_MS, [], { since: 0, acked: false }), { ok: false, error: 'CHANGED' });
  assert.deepEqual(v.run(T0 + FILE_SWEEP_EVERY_MS, [], { acked: false }), { ok: false, error: 'NOT_SYNCED' });
  assert.equal(v.run(T0 + FILE_SWEEP_EVERY_MS, []).head, 4);
});

test('deleting a file or replacing the manifest (a vault made by a move) drops its notes', () => {
  const v = vault();
  const kept = hashOf('kept'), deleted = hashOf('deleted');
  v.put(kept, T0);
  v.put(deleted, T0);
  v.remove(deleted);
  assert.equal(v.note(deleted), undefined);
  // activate() in hosting.mjs swaps the whole manifest for the moved one.
  v.store.query('DELETE FROM file_manifest');
  v.store.query('INSERT INTO file_manifest VALUES (?, ?, ?)', kept, 10, 'vault/moved/' + kept);
  assert.equal(v.store.one('SELECT COUNT(*) AS n FROM file_note').n, 0);
  assert.deepEqual(v.run(T0 + HOUR, [kept]), { ok: true, stored: 1, named: 1, unnamed: 0, deleted: 0, head: 0, allNamed: false });
});

// A small deterministic generator, so a failure names its seed.
function random(seed) {
  let s = seed >>> 0;
  return () => {
    s = (s + 0x6d2b79f5) >>> 0;
    let t = s;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

test('over random puts, deletes, clock jumps and doubt, the vault decides exactly what the desktop\'s PlanBlobSweep decides', () => {
  let doubts = 0;
  for (const seed of [1, 2, 3, 4]) {
    const next = random(seed);
    const v = vault();
    const universe = Array.from({ length: 10 }, (_, i) => hashOf('random ' + i));
    const named = new Set(universe.slice(0, 3));
    const reference = { notes: new Map(), last: 0, stored: new Set() };
    let now = T0;
    let sweeps = 0, deletions = 0;
    for (let step = 0; step < 900; step++) {
      const roll = next();
      const hash = universe[Math.floor(next() * universe.length)];
      if (roll < 0.01) {
        const at = now + Math.floor(next() * 5 * HOUR);
        v.put(hash, at);
        reference.stored.add(hash);
        reference.notes.set(hash, { put: at, age: 0, unnamedMs: 0, unnamed: false });
      } else if (roll < 0.013) {
        v.remove(hash);
        reference.stored.delete(hash);
        reference.notes.delete(hash);
      } else if (roll < 0.02 && !reference.stored.has(hash)) {
        v.legacy(hash);
        reference.stored.add(hash);
      } else if (roll < 0.03) {
        if (named.has(hash)) named.delete(hash); else named.add(hash);
      } else {
        const kind = next();
        now += kind < 0.85 ? FILE_SWEEP_EVERY_MS + Math.floor(next() * HOUR)
          : kind < 0.9 ? Math.floor((1 + next() * 40) * DAY)
            : kind < 0.95 ? -Math.floor((1 + next() * 72) * HOUR)
              : Math.floor(next() * 5 * HOUR);
        if (next() < 0.1) v.advance(1 + Math.floor(next() * 3));
        // Compaction changes nothing: only the reporter's doubt counts every file as named.
        if (next() < 0.05) v.compact();
        const touchedAll = next() < 0.003;
        const last = v.sweep.last();
        const allNamed = touchedAll;
        const result = v.run(now, [...named], { touchedAll });
        if (!result.ok) {
          assert.equal(result.error, 'NOT_DUE', `seed ${seed} step ${step}`);
          assert.ok(last.at && now >= last.at && now - last.at < FILE_SWEEP_EVERY_MS);
          continue;
        }
        sweeps++;
        if (allNamed) doubts++;
        const stored = [...reference.stored].sort();
        const plan = planBlobSweep(reference.notes, stored, allNamed ? new Set(stored) : named, now, reference.last,
          FILE_SWEEP_MAX_STEP_MS, UNUSED_FILE_GRACE_MS);
        reference.notes = plan.notes;
        reference.last = now;
        for (const gone of plan.remove) reference.stored.delete(gone);
        deletions += plan.remove.length;
        const unnamed = [...plan.notes.values()].filter((note) => note.unnamed).length;
        const where = `seed ${seed} step ${step}`;
        assert.equal(result.allNamed, allNamed, where);
        assert.deepEqual({ stored: result.stored, deleted: result.deleted, unnamed: result.unnamed, named: result.named },
          { stored: stored.length, deleted: plan.remove.length, unnamed, named: plan.notes.size - unnamed }, where);
        assert.deepEqual(v.stored(), [...reference.stored].sort(), where);
        // Every note says the same durations: the vault's are readings of its observed clock.
        const { observed } = v.sweep.last();
        for (const [file, note] of plan.notes) {
          const row = v.note(file);
          assert.equal(row.put_at, 0, where);
          assert.equal(observed - row.age_from, note.age, `${where} age ${file}`);
          assert.equal(row.unnamed_from === null ? null : observed - row.unnamed_from, note.unnamed ? note.unnamedMs : null,
            `${where} unnamed ${file}`);
        }
      }
    }
    assert.ok(sweeps > 500 && deletions > 0, `seed ${seed}: ${sweeps} sweeps, ${deletions} deletions`);
  }
  assert.ok(doubts > 0);
});

test('the report limit is the one the transport vectors declare', () => {
  const vectors = JSON.parse(readFileSync(new URL('../../protocol/vectors/transport.json', import.meta.url), 'utf8'));
  assert.equal(MAX_SWEEP_HTTP, vectors.bodyLimits.sweepPost);
});
