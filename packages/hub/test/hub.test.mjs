import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { createHash } from 'node:crypto';
import { DatabaseSync } from 'node:sqlite';
import { encode } from '../../protocol/src/cjson.mjs';
import { addRecord } from '../../protocol/src/membership.mjs';
import { RefHub } from '../../protocol/src/refhub.mjs';
import { bootstrapClient, faultyHub, matches, resolve, runScenario, summarize } from '../../protocol/src/hubdriver.mjs';
import { vectors, unhex } from '../../protocol/test/helpers.mjs';
import { cmd, pin, profile, space } from '../../protocol/scripts/vectors/fixtures.mjs';
import { seal, snapshotOf, world } from '../../protocol/scripts/vectors/world.mjs';
import { Journal } from '../journal.mjs';
import { HubDatabaseError, SCHEMA_VERSION, SqliteHub } from '../hub.mjs';
import { SqlHub } from '../sql-hub.mjs';

const v = vectors('hub.json');
const CALLS = ['createVault', 'appendMember', 'append', 'pull', 'ack', 'putSnapshot', 'compact', 'bootstrap', 'seed', 'putBlob', 'getBlob', 'deleteBlob', 'listBlobs', 'setBlobQuota'];

// A fresh directory per test, removed afterwards.
function withDir(fn) {
  const dir = mkdtempSync(join(tmpdir(), 'crescent-hub-'));
  try { return fn(dir); } finally { rmSync(dir, { recursive: true, force: true }); }
}
const argsOf = (step) => resolve(v.fixtures, step.args ?? []);
const whoOf = (f) => { const key = v.secretKeys[f.as]; return { device: key.device, privateKey: unhex(key.privateKey), publicKey: unhex(key.publicKey) }; };
const flowOptions = (f) => ({ readerVersion: f.readerVersion, anchor: { index: f.anchor.index, hash: f.anchor.hash }, knownKeys: new Map(Object.entries(f.knownKeys ?? {}).map(([e, hx]) => [Number(e), unhex(hx)])) });

// Every `flows` entry of a scenario: a joining device bootstraps from the Hub (through a faulty one for `fault`) and ends in the expected state.
function runFlows(hub, sc, label) {
  let n = 0;
  for (const f of sc.flows ?? []) {
    const got = bootstrapClient(f.fault ? faultyHub(hub, f.fault) : hub, whoOf(f), flowOptions(f));
    for (const [field, value] of Object.entries(f.expect)) assert.deepEqual(got[field], value, `${label} ${sc.name} ${f.as} ${field}`);
    n++;
  }
  return n;
}

// Same-or-explain: compares two answers as canonical JSON (key order normalized) and names the first difference.
function assertSame(actual, expected, label) {
  const a = encode(actual), b = encode(expected);
  if (a === b) return;
  let i = 0;
  while (i < a.length && a[i] === b[i]) i++;
  assert.fail(`${label}: answers differ at character ${i}\n  sqlite: ...${a.slice(Math.max(0, i - 60), i + 120)}\n  ref:    ...${b.slice(Math.max(0, i - 60), i + 120)}`);
}

// A Hub that is closed and opened again from the file before every call: nothing may live only in memory.
function reopening(file) {
  const hub = {};
  for (const call of CALLS) {
    hub[call] = (...args) => {
      const h = new SqliteHub(file);
      try { return h[call](...args); } finally { h.close(); }
    };
  }
  return hub;
}
// Two live objects on one file, used in turn: each must pick up what the other stored (chain records included).
function alternating(file) {
  const hubs = [new SqliteHub(file), new SqliteHub(file)];
  let turn = 0;
  const hub = { close: () => hubs.forEach((h) => h.close()) };
  for (const call of CALLS) hub[call] = (...args) => hubs[turn++ % 2][call](...args);
  return hub;
}

// A dump of every table of the file, row by row, from a second connection.
function dump(file) {
  const db = new DatabaseSync(file);
  try {
    db.exec('PRAGMA query_only = ON');
    const tables = db.prepare("SELECT name FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%' ORDER BY name").all().map((r) => r.name);
    return Object.fromEntries(tables.map((t) => [t, db.prepare(`SELECT * FROM "${t}" ORDER BY rowid`).all().map((r) => ({ ...r }))]));
  } finally { db.close(); }
}
function withSecondConnection(file, fn) {
  const db = new DatabaseSync(file);
  try { db.exec('PRAGMA busy_timeout = 5000'); return fn(db); } finally { db.close(); }
}

test('hub vectors: every scenario passes on the SQLite Hub, and every joining device reaches the expected state', () => {
  let flows = 0;
  for (const sc of v.scenarios) {
    const hub = new SqliteHub(':memory:');
    try {
      assert.deepEqual(runScenario(hub, v.fixtures, sc.steps), [], sc.name);
      flows += runFlows(hub, sc, 'memory');
    } finally { hub.close(); }
  }
  assert.ok(flows >= 11);
});

test('hub vectors: the same scenarios on a file, closing and reopening the Hub before every call', () => {
  let flows = 0;
  for (const sc of v.scenarios) {
    withDir((dir) => {
      const hub = reopening(join(dir, 'hub.db'));
      assert.deepEqual(runScenario(hub, v.fixtures, sc.steps), [], sc.name);
      flows += runFlows(hub, sc, 'reopened');
    });
  }
  assert.ok(flows >= 11);
});

test('hub vectors: two live objects on one file, used in turn, give the same answers', () => {
  for (const sc of v.scenarios) {
    withDir((dir) => {
      const hub = alternating(join(dir, 'hub.db'));
      try {
        assert.deepEqual(runScenario(hub, v.fixtures, sc.steps), [], sc.name);
        runFlows(hub, sc, 'alternating');
      } finally { hub.close(); }
    });
  }
});

test('differential: the SQLite Hub and the reference Hub give identical full answers, call by call', () => {
  let calls = 0, flows = 0;
  const lockstep = (sc, ref, other, label) => {
    sc.steps.forEach((step, i) => {
      const a = ref[step.call](...argsOf(step), step.now ?? 0);
      const b = other[step.call](...argsOf(step), step.now ?? 0);
      assertSame(b, a, `${label} ${sc.name} step ${i} ${step.call}`);
      calls++;
    });
    for (const f of sc.flows ?? []) {
      const viaRef = bootstrapClient(f.fault ? faultyHub(ref, f.fault) : ref, whoOf(f), flowOptions(f));
      const viaOther = bootstrapClient(f.fault ? faultyHub(other, f.fault) : other, whoOf(f), flowOptions(f));
      assertSame(viaOther, viaRef, `${label} ${sc.name} flow ${f.as}`);
      flows++;
    }
    // the stored state must also agree after the scenario: the same answers to a read from every device the vector names
    const devices = new Set(sc.steps.filter((s) => s.call === 'pull' || s.call === 'ack' || s.call === 'bootstrap').map((s) => argsOf(s)[0]));
    for (const d of devices) {
      assertSame(other.pull(d, 0, 1000, 5), ref.pull(d, 0, 1000, 5), `${label} ${sc.name} final pull ${d}`);
      assertSame(other.bootstrap(d, 5), ref.bootstrap(d, 5), `${label} ${sc.name} final bootstrap ${d}`);
    }
  };
  for (const sc of v.scenarios) {
    const other = new SqliteHub(':memory:');
    try { lockstep(sc, new RefHub(), other, 'memory'); } finally { other.close(); }
    withDir((dir) => lockstep(sc, new RefHub(), reopening(join(dir, 'hub.db')), 'reopened'));
  }
  assert.ok(calls > 400 && flows >= 22);
});

test('atomicity: a refused call leaves every table exactly as it was', () => {
  let refusals = 0;
  for (const sc of v.scenarios) {
    withDir((dir) => {
      const file = join(dir, 'hub.db');
      const hub = new SqliteHub(file);
      try {
        sc.steps.forEach((step, i) => {
          const refused = step.expect.ok === false;
          const before = refused ? dump(file) : null;
          const actual = summarize(step.call, hub[step.call](...argsOf(step), step.now ?? 0));
          assert.ok(matches(actual, step.expect), `${sc.name} step ${i} ${step.call}`);
          if (refused) { assert.deepEqual(dump(file), before, `${sc.name} step ${i} ${step.call} ${step.expect.error} changed the database`); refusals++; }
        });
      } finally { hub.close(); }
    });
  }
  assert.ok(refusals > 40, `only ${refusals} refusals were checked`);
});

test('shared SQLite Hub rolls back a refused call and publishes membership only after commit', () => {
  const [record, stale] = resolve(v.fixtures, [{ $ref: 'r.create' }, { $ref: 'e.d3e2' }]);
  const db = new DatabaseSync(':memory:');
  db.exec("CREATE TABLE host_writes (id INTEGER PRIMARY KEY)");
  let failCommit = false;
  const commitFailure = new Error('commit rejected by host');
  const hub = new SqlHub(db, (callback) => {
    db.exec('BEGIN IMMEDIATE');
    try {
      db.exec('INSERT INTO host_writes DEFAULT VALUES');
      const result = callback();
      if (failCommit) throw commitFailure;
      db.exec('COMMIT');
      return result;
    } catch (error) {
      db.exec('ROLLBACK');
      throw error;
    }
  }, { sharedDatabase: true });
  const count = (table) => db.prepare(`SELECT COUNT(*) AS n FROM ${table}`).get().n;
  try {
    assert.equal(count('host_writes'), 1);
    failCommit = true;
    assert.throws(() => hub.createVault(record, 100), (error) => error === commitFailure);
    assert.equal(count('host_writes'), 1);
    assert.equal(count('records'), 0);
    assert.equal(count('journal'), 0);
    assert.equal(count('last_seen'), 0);
    failCommit = false;
    assert.deepEqual(hub.createVault(record, 100), { ok: true, seq: 1, epoch: 1 });
    assert.equal(count('host_writes'), 2);
    assert.deepEqual(hub.append(stale, 200), { ok: false, error: 'EPOCH_STALE', epoch: 1 });
    assert.equal(count('host_writes'), 2);

    const identity = hub.memberForAuthentication(record.device);
    assert.deepEqual(identity, { active: true, role: 'member', publicKey: Buffer.from(record.publicKey, 'base64') });
    identity.publicKey.fill(0);
    assert.deepEqual(hub.memberForAuthentication(record.device).publicKey, Buffer.from(record.publicKey, 'base64'));
    assert.equal(hub.memberForAuthentication('unknown'), null);
  } finally { hub.close(); }
});

test('snapshot adapter commits metadata only after sealed bytes are available', () => {
  const seed = v.scenarios.find((scenario) => scenario.name === 'seed-a-new-hub').steps
    .find((step) => step.call === 'seed' && step.expect.ok);
  const [bundle] = argsOf(seed);
  const db = new DatabaseSync(':memory:');
  const stored = { object: 'checkpoint' };
  let available = false;
  const hub = new SqlHub(db, (callback) => {
    db.exec('BEGIN IMMEDIATE');
    try {
      const result = callback();
      db.exec('COMMIT');
      return result;
    } catch (error) {
      db.exec('ROLLBACK');
      throw error;
    }
  }, {
    encodeSnapshot(snapshot) {
      assert.strictEqual(snapshot, bundle.snapshot);
      if (!available) throw new Error('snapshot not in storage');
      return encode(stored);
    },
  });
  try {
    assert.throws(() => hub.seed(bundle, 100), /snapshot not in storage/);
    assert.equal(hub.memberForAuthentication(bundle.snapshot.device), null);
    assert.equal(db.prepare('SELECT COUNT(*) AS n FROM snapshot').get().n, 0);
    available = true;
    assert.deepEqual(hub.seed(bundle, 100), { ok: true, head: bundle.snapshot.upTo, epoch: bundle.snapshot.keyEpoch });
    assert.deepEqual(hub.bootstrap(bundle.snapshot.device, 200).snapshot, stored);
  } finally { hub.close(); }
});

// For each call, a trigger that aborts its LAST write, so everything the call wrote before it is half-done work that must be rolled back.
const FAULTS = {
  createVault: 'BEFORE UPDATE ON hub_state WHEN NEW.epoch_start <> OLD.epoch_start',
  appendMember: 'BEFORE INSERT ON wraps',
  append: 'BEFORE INSERT ON receipts',
  putSnapshot: 'BEFORE INSERT ON snapshot',
  compact: 'BEFORE UPDATE ON hub_state WHEN NEW.compacted_through <> OLD.compacted_through',
  seed: 'BEFORE INSERT ON last_seen',
  putBlob: 'BEFORE INSERT ON last_seen',  // after the file was written (and the only write of a file it already had)
  deleteBlob: 'BEFORE DELETE ON blobs',
};
test('atomicity: a failure in the middle of a call (not a refusal) rolls the whole call back and the object stays usable', () => {
  const injected = Object.fromEntries(Object.keys(FAULTS).map((k) => [k, 0]));
  for (const sc of v.scenarios) {
    withDir((dir) => {
      const file = join(dir, 'hub.db');
      const hub = new SqliteHub(file);
      try {
        sc.steps.forEach((step, i) => {
          const label = `${sc.name} step ${i} ${step.call}`;
          const run = () => hub[step.call](...argsOf(step), step.now ?? 0);
          if (!FAULTS[step.call]) { assert.ok(matches(summarize(step.call, run()), step.expect), label); return; }
          const before = dump(file);
          withSecondConnection(file, (db) => db.exec(`CREATE TRIGGER injected_fault ${FAULTS[step.call]} BEGIN SELECT RAISE(ABORT, 'injected fault'); END`));
          let threw = null, answer;
          try { answer = run(); } catch (e) { threw = e; }
          withSecondConnection(file, (db) => db.exec('DROP TRIGGER injected_fault'));
          if (threw) {
            assert.match(threw.message, /injected fault/, label);
            assert.deepEqual(dump(file), before, `${label}: a failed call left a partial write`);
            injected[step.call]++;
            answer = run(); // the same object, the same call, without the fault: the object must not have moved on
          }
          assert.ok(matches(summarize(step.call, answer), step.expect), label);
        });
      } finally { hub.close(); }
    });
  }
  for (const [call, n] of Object.entries(injected)) assert.ok(n > 0, `no ${call} call was interrupted`);
});

test('liveness: a refused putSnapshot is not a sign of life and a stored one is, the same as on the reference Hub', () => {
  // `compact` lists as stale every ordinary device not seen for 90 days. Both Hubs record the author as seen only when the snapshot is acknowledged.
  const DAY = 24 * 60 * 60 * 1000;
  const sc = v.scenarios.find((s) => s.name === 'snapshot-checks');
  const refusedAt = 15, storedAt = 21; // snapBadIndex (BAD_REQUEST) and snap8 (stored:true)
  assert.equal(sc.steps[refusedAt].expect.error, 'BAD_REQUEST');
  assert.equal(sc.steps[storedAt].expect.stored, true);
  const afterwards = (stepIndex) => {
    const sqlite = new SqliteHub(':memory:'), ref = new RefHub();
    try {
      sc.steps.slice(0, stepIndex).forEach((step) => { for (const hub of [ref, sqlite]) hub[step.call](...argsOf(step), step.now ?? 0); });
      const step = sc.steps[stepIndex];
      const answers = [ref, sqlite].map((hub) => summarize(step.call, hub[step.call](...argsOf(step), 200 * DAY)));
      assertSame(answers[1], answers[0], 'the snapshot answer itself');
      return { author: argsOf(step)[0].device, ref: ref.compact(200 * DAY + 1), sqlite: sqlite.compact(200 * DAY + 1) };
    } finally { sqlite.close(); }
  };
  const refused = afterwards(refusedAt);
  assert.ok(refused.ref.stale.includes(refused.author), 'the reference Hub does not count a refused snapshot as a sign of life');
  assertSame(refused.sqlite, refused.ref, 'and neither does the SQLite Hub');
  const stored = afterwards(storedAt);
  assertSame(stored.sqlite, stored.ref, 'a snapshot that is stored counts in both');
  assert.ok(!stored.sqlite.stale.includes(stored.author));
});

test('schema: a fresh database records its version; a different version, or a database that is not a Hub, is refused', () => {
  withDir((dir) => {
    const file = join(dir, 'hub.db');
    new SqliteHub(file).close();
    assert.equal(withSecondConnection(file, (db) => db.prepare("SELECT value FROM hub_meta WHERE key = 'schema_version'").get().value), String(SCHEMA_VERSION));
    new SqliteHub(file).close(); // and it opens again

    for (const version of [String(SCHEMA_VERSION + 1), '0', 'two']) {
      withSecondConnection(file, (db) => db.prepare("UPDATE hub_meta SET value = ? WHERE key = 'schema_version'").run(version));
      assert.throws(() => new SqliteHub(file), (e) => e instanceof HubDatabaseError && e.code === 'UNSUPPORTED_SCHEMA_VERSION' && /schema version/.test(e.message), `version ${version}`);
    }
    withSecondConnection(file, (db) => db.exec("DELETE FROM hub_meta WHERE key = 'schema_version'"));
    assert.throws(() => new SqliteHub(file), (e) => e instanceof HubDatabaseError && e.code === 'UNSUPPORTED_SCHEMA_VERSION');
    // the refusals changed nothing: put the version back and the same file opens
    withSecondConnection(file, (db) => db.prepare("INSERT INTO hub_meta (key, value) VALUES ('schema_version', ?)").run(String(SCHEMA_VERSION)));
    new SqliteHub(file).close();

    const other = join(dir, 'v1.db');
    new Journal(other).db.close(); // the v1 journal's own file
    assert.throws(() => new SqliteHub(other), (e) => e instanceof HubDatabaseError && e.code === 'NOT_A_HUB_DATABASE');
  });
});

test('files: a file damaged where it is kept is missing to a reader, and putting it back replaces it, on both Hubs', () => {
  const sc = v.scenarios.find((s) => s.name === 'blobs');
  const steps = sc.steps.filter((s) => !/Blob/.test(s.call));
  const put = sc.steps.find((s) => s.call === 'putBlob' && s.expect.ok === true && s.expect.stored === true);
  const [device, hash, bytes] = argsOf(put);
  withDir((dir) => {
    const file = join(dir, 'hub.db');
    const sqlite = new SqliteHub(file);
    const ref = new RefHub();
    try {
      for (const hub of [sqlite, ref]) assert.deepEqual(runScenario(hub, v.fixtures, steps), []);
      for (const hub of [sqlite, ref]) assert.deepEqual(hub.putBlob(device, hash, bytes, 0), { ok: true, stored: true });
      // damage both copies
      withSecondConnection(file, (db) => db.prepare('UPDATE blobs SET body = ? WHERE hash = ?').run(Buffer.from('not the file'), hash));
      ref.blobs.set(hash, Buffer.from('not the file'));
      for (const hub of [sqlite, ref]) {
        assert.equal(hub.getBlob(device, hash, 0).error, 'NOT_FOUND', 'damaged is missing');
        assert.deepEqual(hub.putBlob(device, hash, bytes, 0), { ok: true, stored: true }, 'and a put replaces it');
        assert.equal(hub.getBlob(device, hash, 0).bytes, bytes, 'the real bytes come back');
        assert.deepEqual(hub.putBlob(device, hash, bytes, 0), { ok: true, stored: false }, 'then it is kept');
      }
      // a damaged file counts as the bytes it now holds, in the room and in the list, on both Hubs
      const other = Buffer.from('a second sealed file, twenty bytes or so');
      const otherHash = createHash('sha256').update(other).digest('hex');
      withSecondConnection(file, (db) => db.prepare('UPDATE blobs SET body = ? WHERE hash = ?').run(Buffer.from('xxxx'), hash));
      ref.blobs.set(hash, Buffer.from('xxxx'));
      for (const hub of [sqlite, ref]) hub.setBlobQuota(4 + other.length, 0);
      const answers = [sqlite, ref].map((hub) => [hub.putBlob(device, otherHash, other.toString('base64'), 0), hub.listBlobs(device, '', 1000, 0)]);
      assert.deepEqual(answers[0], answers[1], 'the SQLite Hub answers as the reference Hub');
      assert.deepEqual(answers[1][0], { ok: true, stored: true });
    } finally { sqlite.close(); }
  });
});

test('schema: a version-1 database (before files) gains the files table when opened, and keeps everything it held', () => {
  const sc = v.scenarios.find((s) => s.name === 'blobs');
  withDir((dir) => {
    const file = join(dir, 'hub.db');
    const hub = new SqliteHub(file);
    const steps = sc.steps.filter((s) => !/Blob/.test(s.call));
    try { assert.deepEqual(runScenario(hub, v.fixtures, steps), []); } finally { hub.close(); }
    withSecondConnection(file, (db) => db.exec("DROP TABLE blobs; UPDATE hub_meta SET value = '1' WHERE key = 'schema_version'"));
    const before = dump(file);
    const reopened = new SqliteHub(file);
    try {
      const after = dump(file);
      assert.equal(after.hub_meta.find((r) => r.key === 'schema_version').value, String(SCHEMA_VERSION));
      assert.deepEqual(after.blobs, []);
      for (const t of Object.keys(before)) if (t !== 'hub_meta') assert.deepEqual(after[t], before[t], t);
      const member = argsOf(sc.steps.find((s) => s.call === 'putBlob' && s.expect.ok === true));
      const put = reopened.putBlob(...member, 0);
      assert.deepEqual(put, { ok: true, stored: true });
      assert.equal(reopened.listBlobs(member[0], '', 1000, 0).blobs.length, 1);
    } finally { reopened.close(); }
    new SqliteHub(file).close(); // and a version-2 file opens as it is
  });
});

test('schema: a stored chain that does not verify is a database fault, never a protocol answer', () => {
  const sc = v.scenarios.find((s) => s.name === 'journal-basics');
  withDir((dir) => {
    const file = join(dir, 'hub.db');
    const hub = new SqliteHub(file);
    try { assert.deepEqual(runScenario(hub, v.fixtures, sc.steps), []); } finally { hub.close(); }
    withSecondConnection(file, (db) => db.exec("UPDATE records SET body = replace(body, '\"epoch\":1', '\"epoch\":7') WHERE idx = 1"));
    assert.throws(() => new SqliteHub(file), (e) => e instanceof HubDatabaseError && e.code === 'CORRUPT_DATABASE');
  });
});

test('storage: receipts are found by index, the foreign keys are on, and a closed Hub refuses calls', () => {
  withDir((dir) => {
    const file = join(dir, 'hub.db');
    const hub = new SqliteHub(file);
    withSecondConnection(file, (db) => {
      const indexes = db.prepare("PRAGMA index_list('receipts')").all().filter((i) => i.unique).map((i) => db.prepare(`PRAGMA index_info('${i.name}')`).all().map((c) => c.name).join(','));
      assert.ok(indexes.includes('device,command_id'), 'a unique index on (device, command_id) answers the commandId check');
      assert.ok(indexes.includes('device,device_seq'));
      assert.equal(db.prepare('PRAGMA journal_mode').get().journal_mode, 'wal');
    });
    hub.close();
    hub.close(); // closing twice is harmless
    assert.throws(() => hub.pull('x'.repeat(22)), /closed/);
  });
});

test('shared SQLite Hub rejects an adapter with foreign keys disabled', () => {
  const db = new DatabaseSync(':memory:', { enableForeignKeyConstraints: false });
  assert.throws(() => new SqlHub(db, (callback) => callback()), (error) =>
    error instanceof HubDatabaseError && error.code === 'FOREIGN_KEYS_DISABLED');
});

test('persistence: head, counters and compaction survive a restart (a vector run in two halves)', () => {
  const sc = v.scenarios.find((s) => s.name === 'snapshots-and-compaction');
  const half = Math.floor(sc.steps.length / 2);
  withDir((dir) => {
    const file = join(dir, 'hub.db');
    const first = new SqliteHub(file);
    assert.deepEqual(runScenario(first, v.fixtures, sc.steps.slice(0, half)), []);
    first.close();
    const second = new SqliteHub(file);
    try {
      const rest = runScenario(second, v.fixtures, sc.steps.slice(half));
      assert.deepEqual(rest.map((p) => p.replace(/^step (\d+)/, (_, n) => `step ${Number(n) + half}`)), []);
    } finally { second.close(); }
  });
});

test('pulls are cut by bytes, exactly where the reference Hub cuts them, and a client following to the head sees every entry', () => {
  const w = world();
  const N = 300;
  const desktop = w.k.desktop.device;
  const big = 'https://example.com/' + 'x'.repeat(8000);
  const envelopes = [seal(w, 'desktop', 1, 1, cmd('p-1', [profile('prof'), space('home', 'prof', 'Home')]))];
  for (let n = 2; n <= N; n++) envelopes.push(seal(w, 'desktop', 1, n, cmd(`p-${n}`, [pin(`pin-p${n}`, 'home', big + n, `P ${n}`)])));
  const ref = new RefHub(), hub = new SqliteHub(':memory:');
  try {
    const both = (call, ...args) => { const a = ref[call](...args); assertSame(hub[call](...args), a, `${call} ${JSON.stringify(args).slice(0, 40)}`); return a; };
    for (const r of [w.create, w.addRecovery, w.addPhone1]) both(r.type === 'vault.create' ? 'createVault' : 'appendMember', r, 1000);
    envelopes.forEach((e, i) => both('append', e, 1000 + i));
    const head = N + 3, seqs = [], sizes = [];
    for (let after = 0; after < head;) {
      const page = both('pull', desktop, after, 1000, 5000);
      assert.ok(page.entries.length >= 1);
      assert.ok(Buffer.byteLength(encode(page)) <= 1024 * 1024, 'a page fits the 1 MiB body');
      sizes.push(page.entries.length);
      seqs.push(...page.entries.map((e) => e.seq));
      after = page.entries.at(-1).seq;
    }
    assert.ok(sizes.length >= 3 && sizes.every((n) => n < 1000), `the pages were cut by bytes: ${sizes}`);
    assert.deepEqual(seqs, Array.from({ length: head }, (_, i) => i + 1));
  } finally { hub.close(); }
});

// The vectors are small; this one runs 1,500 real signed envelopes through both Hubs (a file for the SQLite one), pages through the journal,
// snapshots, acknowledges and compacts, then closes and reopens. The same answers at every call, and the compaction is visible in the tables.
test('at scale: 1,500 ops, paged pulls, a snapshot and compaction give the reference Hub\'s answers, before and after a restart', () => {
  const w = world();
  const N = 1500;
  const desktop = w.k.desktop.device, phone = w.k.phone1.device;
  const envelopes = [seal(w, 'desktop', 1, 1, cmd('b-1', [profile('prof'), space('home', 'prof', 'Home')]))];
  for (let n = 2; n <= N; n++) envelopes.push(seal(w, 'desktop', 1, n, cmd(`b-${n}`, [pin(`pin-b${n}`, 'home', `https://example.com/b${n}`, `B ${n}`)])));
  withDir((dir) => {
    const file = join(dir, 'hub.db');
    const ref = new RefHub();
    let hub = new SqliteHub(file);
    try {
      const both = (call, ...args) => { const a = ref[call](...args); assertSame(hub[call](...args), a, `${call} ${JSON.stringify(args).slice(0, 40)}`); return a; };
      for (const r of [w.create, w.addRecovery, w.addPhone1]) both(r.type === 'vault.create' ? 'createVault' : 'appendMember', r, 1000);
      envelopes.forEach((e, i) => assert.deepEqual(both('append', e, 1000 + i), { ok: true, seq: i + 4, duplicate: false }));
      const head = N + 3;
      assert.deepEqual(both('append', envelopes[10], 5000), { ok: true, seq: 14, duplicate: true });
      assert.deepEqual(both('append', envelopes[N - 1], 5000), { ok: true, seq: head, duplicate: true });

      const seqs = [];
      for (let after = 0; ;) {
        const page = both('pull', desktop, after, 1000, 6000);
        seqs.push(...page.entries.map((e) => e.seq));
        if (page.entries.length < 1000) break;
        after = page.entries.at(-1).seq;
      }
      assert.deepEqual(seqs, Array.from({ length: head }, (_, i) => i + 1));

      both('ack', desktop, head, 7000); both('ack', phone, head, 7000);
      const snapshot = snapshotOf(w, 'desktop', head, 1, 3, { [desktop]: N }, [], 'bulk');
      assert.deepEqual(both('putSnapshot', snapshot, 8000), { ok: true, stored: true });
      assert.deepEqual(both('compact', 9000), { ok: true, compactedThrough: head, stale: [] });
      assert.equal(both('pull', desktop, 0, 100, 9000).error, 'STALE_CURSOR');

      hub.close(); hub = new SqliteHub(file); // a restart changes nothing
      assert.deepEqual(both('append', envelopes[0], 9500), { ok: true, seq: 0, duplicate: true }); // compacted: "already inside a snapshot"
      const next = seal(w, 'desktop', 1, N + 1, cmd('b-next', [pin('pin-next', 'home', 'https://example.com/next', 'Next')]));
      assert.deepEqual(both('append', next, 9600), { ok: true, seq: head + 1, duplicate: false });
      both('bootstrap', desktop, 9700); both('pull', desktop, head, 1000, 9700);
      withSecondConnection(file, (db) => {
        assert.equal(db.prepare('SELECT COUNT(*) AS n FROM journal WHERE kind = \'op\'').get().n, 1, 'compaction deleted the ops it covers');
        assert.equal(db.prepare('SELECT COUNT(*) AS n FROM receipts').get().n, 1, 'and their receipts');
        assert.equal(db.prepare('SELECT COUNT(*) AS n FROM journal WHERE kind = \'member\'').get().n, 3, 'and kept the membership entries');
      });
    } finally { hub.close(); }
  });
});

// SPEC 8.9: this Hub is never moved from or to in the first release; GET /v2/handover answers an empty list and the chain.
test('handover: no hub.move records, the whole chain, members only', () => {
  const w = world();
  const hub = new SqliteHub(':memory:');
  try {
    assert.equal(hub.handover(w.k.desktop.device, 0).error, 'NOT_FOUND');
    for (const r of [w.create, w.addRecovery, w.addPhone1]) assert.equal((r.type === 'vault.create' ? hub.createVault(r, 0) : hub.appendMember(r, 0)).ok, true);
    const answer = hub.handover(w.k.phone1.device, 0);
    assert.equal(answer.ok, true);
    assert.deepEqual(answer.moves, []);
    assert.equal(answer.membership.length, 3);
    assert.equal(hub.handover(w.k.stranger.device, 0).error, 'UNAUTHORIZED');
    assert.equal(hub.handover(w.k.recovery.device, 0).error, 'UNAUTHORIZED');
  } finally { hub.close(); }
});

test('a personal Hub caller cannot stage a recovery add without a current checkpoint', () => {
  const hub = new SqliteHub();
  try {
    const w = world();
    assert.equal(hub.createVault(w.create).ok, true);
    for (const record of [w.addRecovery, w.addPhone1, w.revokeAfterPhone1]) {
      assert.equal(hub.appendMember(record).ok, true);
    }
    const recoveryAdd = addRecord({ vault: w.create.vault, prev: w.revokeAfterPhone1, index: 5, epoch: 2,
      signerKey: w.k.recovery, publicKey: w.k.phone2.publicKey, vaultKey: w.K[2] });
    assert.equal(hub.appendMember(recoveryAdd, 0, { recoveryCheckpointFollows: true }).error, 'SNAPSHOT_REQUIRED');
    assert.equal(hub.replaceMember(recoveryAdd).error, 'UNAUTHORIZED');
    assert.equal(hub.bootstrap(w.k.recovery.device).head, 4);
    assert.equal(hub.memberForAuthentication(w.k.phone2.device), null);
  } finally {
    hub.close();
  }
});

// A state no member could bootstrap is never accepted (Astra review of #335-#344, P2 "bootstrap over 48 MiB"), on every
// JS Hub, at the exact bound of SPEC 8.5 (fix round 2, review-notes/astra-recheck-stack-cd3b26d7.md: P2 "the bootstrap
// rule is missing from RefHub" and P3 "the estimate is too loose near the limit").
test('RefHub seeds a history with more wraps than a call takes arguments, and keeps every wrap (re-check 2, P2)', () => {
  const w = world();
  const membership = [w.create, w.addRecovery, w.addPhone1];
  const snapshot = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'many-wraps');
  const reference = new RefHub();
  assert.equal(reference.seed({ membership, snapshot }).ok, true);
  const total = reference.wraps.length;
  assert.ok(total > 1, 'the chain carries more than one wrap');
  // Stand in for the engine's limit on a call's arguments (about 100,000 or more in V8) with one just below this
  // chain's wraps, so a spread of every wrap into one call fails as a long history's does.
  const push = Array.prototype.push;
  Array.prototype.push = function (...items) {
    if (items.length >= total) throw new RangeError('Maximum call stack size exceeded');
    return push.apply(this, items);
  };
  let hub, answer;
  try {
    hub = new RefHub();
    answer = hub.seed({ membership, snapshot });
  } finally {
    Array.prototype.push = push;
  }
  assert.equal(answer.ok, true, JSON.stringify(answer));
  assert.equal(hub.wraps.length, total, 'every wrap is kept');
  const kit = hub.bootstrap(w.k.recovery.device, 0);
  assert.equal(kit.ok, true, JSON.stringify(kit));
  assert.ok(kit.wraps.length > 0, 'the Recovery Kit gets its wraps');
});

test('every JS Hub admits a call that leaves a widest bootstrap body of exactly its limit, refuses it a byte over, and then stores nothing', async () => {
  const { MAX_BOOTSTRAP_BYTES } = await import('../../protocol/src/refhub.mjs');
  const { revokeRecord } = await import('../../protocol/src/membership.mjs');
  assert.equal(MAX_BOOTSTRAP_BYTES, vectors('transport.json').bodyLimits.bootstrap);
  const w = world();
  const { desktop, phone1 } = w.k;
  // A checkpoint whose state holds 50 pins with addresses and titles that do not compress (about 14 KB sealed): a cheap
  // stand-in for a 24 MiB one against a lowered limit.
  const unique = (i, tag) => createHash('sha256').update(tag + i).digest('hex');
  const big = cmd('big', [profile('prof'), space('home', 'prof'), ...Array.from({ length: 50 }, (_, i) =>
    pin('pin-' + i, 'home', 'https://example.com/' + unique(i, 'address '), unique(i, 'title '), 'a' + String(i).padStart(4, '0')))]);
  const bigAt = (who, upTo, epoch, index, tag, deviceSeqs = {}) =>
    snapshotOf(w, who, upTo, epoch, index, deviceSeqs, [{ command: big, device: desktop.device, seq: 1 }], tag);
  assert.ok(Buffer.byteLength(encode(bigAt('desktop', 3, 1, 3, 'limit-size'))) > 10_000);
  const member = [w.create, w.addRecovery, w.addPhone1];
  const restore = w.restorePhone2;
  const revoke = revokeRecord({ vault: w.create.vault, prev: restore, index: 5, newEpoch: 2, signerKey: w.k.phone2,
    device: phone1.device, remaining: [desktop, w.k.recovery, w.k.phone2], newVaultKey: w.K[2] });
  const seeded = (snapshot) => (hub) => assert.equal(hub.seed({ membership: member, snapshot }).ok, true);
  const small = snapshotOf(w, 'desktop', 3, 1, 3, {}, [], 'limit-small');
  // Each call, the state it is made in, and the Hubs that have it (the in-memory reference Hub has no replaceMember).
  const cases = {
    seed: [() => {}, (hub) => hub.seed({ membership: member, snapshot: bigAt('desktop', 3, 1, 3, 'limit-seed') })],
    putSnapshot: [(hub) => {
      seeded(small)(hub);
      assert.equal(hub.append(seal(w, 'desktop', 1, 1, big)).seq, 4);
    }, (hub) => hub.putSnapshot(bigAt('desktop', 4, 1, 3, 'limit-put', { [desktop.device]: 1 }))],
    'appendMember (add)': [seeded(bigAt('desktop', 3, 1, 3, 'limit-member')), (hub) => hub.appendMember(w.addPhone2)],
    'appendMember (revoke)': [(hub) => {
      seeded(bigAt('desktop', 3, 1, 3, 'limit-revoke'))(hub);
      assert.equal(hub.appendMember(w.addPhone2).ok, true);
    }, (hub) => hub.appendMember(w.revokePhone1)],
    'appendMember (no snapshot)': [(hub) => assert.equal(hub.createVault(w.create).ok, true), (hub) => hub.appendMember(w.addRecovery)],
    replaceMember: [seeded(small), (hub) => hub.replaceMember(restore, revoke, bigAt('phone2', 5, 2, 5, 'limit-replace')), 'sql'],
  };
  // The bootstrap body of every active member as the transport sends it: the answer without `ok` (no `v`), in JSON.
  const bodies = (hub) => Object.values(w.k).flatMap((key) => {
    const { ok, ...answer } = hub.bootstrap(key.device, 0);
    return ok ? [answer] : [];
  });
  const size = (answer) => Buffer.byteLength(JSON.stringify(answer));
  const largest = (hub) => Math.max(0, ...bodies(hub).map(size));
  // The same bodies once what grows with no check has grown as far as it can: head to 2^53 - 1, compactedThrough to
  // `after` (compaction never passes the snapshot's upTo). SPEC 8.5 admits a call when this is within the limit.
  const widest = (hub) => Math.max(0, ...bodies(hub).map((answer) =>
    size({ ...answer, head: Number.MAX_SAFE_INTEGER, compactedThrough: answer.after })));
  withDir((dir) => {
    let n = 0;
    const hubs = {
      ref: (maxBootstrapBytes) => new RefHub({ maxBootstrapBytes }),
      sql: (maxBootstrapBytes) => {
        const db = new DatabaseSync(join(dir, `hub-${n++}.sqlite`));
        db.exec('PRAGMA foreign_keys = ON');
        return new SqlHub(db, (callback) => {
          db.exec('BEGIN IMMEDIATE');
          try {
            const result = callback();
            db.exec('COMMIT');
            return result;
          } catch (error) {
            db.exec('ROLLBACK');
            throw error;
          }
        }, { maxBootstrapBytes, allowRecoveryReplacement: true });
      },
    };
    let checked = 0;
    for (const [hubName, open] of Object.entries(hubs)) {
      for (const [name, [build, call, only]] of Object.entries(cases)) {
        if (only && only !== hubName) continue;
        const label = `${hubName} ${name}`;
        // The state the call leaves, measured where nothing limits it.
        const reference = open(Infinity);
        build(reference);
        assert.equal(call(reference).ok, true, label);
        const limit = widest(reference);
        // Only head and compactedThrough are reserved, each by the digits it can still gain.
        const [answer] = bodies(reference);
        assert.equal(limit - largest(reference), 16 - String(answer.head).length +
          String(answer.after).length - String(answer.compactedThrough).length, label);
        reference.close?.();
        // At the limit: stored, and every member's answer is within it.
        const exact = open(limit);
        build(exact);
        assert.equal(call(exact).ok, true, label);
        assert.equal(widest(exact), limit, label);
        assert.ok(largest(exact) <= limit, label);
        exact.close?.();
        // A byte over it: refused, and the Hub answers as before.
        const over = open(limit - 1);
        build(over);
        const before = JSON.stringify(bodies(over));
        assert.equal(call(over).error, 'TOO_LARGE', label);
        assert.equal(JSON.stringify(bodies(over)), before, label);
        over.close?.();
        checked++;
      }
    }
    assert.equal(checked, 11);
  });
});
