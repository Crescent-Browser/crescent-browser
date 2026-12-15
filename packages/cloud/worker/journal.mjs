// Copyright 2026 Crescent Authors. MIT License.
import { SqlHub } from '../../hub/sql-hub.mjs';

class Rollback extends Error {
  constructor(answer) {
    super('discard hosted transaction');
    this.answer = answer;
  }
}

// file_note, file_sweep and their trigger hold the sweep of unused files (sweep.mjs). A vault opened before they
// existed gets them empty: its files have no notes and count as put at their first sweep.
// hosted_account is the live hosting; generation is how many times Crescent Cloud has hosted the vault (vault.mjs).
// hosted_retirement is the tombstone: generation is the newest retired hosting (every older one is retired too); hub_key
// the transport key of the last hosting it retired, and receipt the last host.transfer receipt that hosting accepted
// (none if it never moved): the anchor a newer hosting must start from; retired_at when that hosting was retired (a
// newer one refuses every request signed before then, transport.mjs); replay_until when no signed request of the retired
// hosting can pass any more: its last stored nonce expired and RETIREMENT_WINDOW_MS passed since retired_at; cleared = 1
// once nothing of the retired hosting is left: its tables, its R2 objects, and that time. purge_after is where the purge
// of its R2 objects goes on (the last key it tried) and purge_failed whether a deletion failed in the current pass: a
// pass that ends with a failure starts over from the first key, not before purge_not_before (objects.mjs, purge).
// hosted_outcome holds each move's terminal outcome by move id (hosting.mjs): committed with its receipt, or refused with
// the hosting's signed refusal (none for a move stopped before its booking arrived, which no computer ever held). computer
// is the pin of the computer's side of the booking, which proves the original computer when it asks for the outcome
// (vault.mjs, #moveScoped). recorded and acknowledged are set by the accounts service and by that computer, in either
// order; once both are, the evidence goes (released) and the row stays as the move id's fence. The retirement's purge
// and the account's erasure leave these rows. A move home's committed outcome is also what retire(moved) checks.
const HOSTED_SCHEMA = `
CREATE TABLE IF NOT EXISTS hosted_account (
  id INTEGER PRIMARY KEY CHECK (id = 1),
  account TEXT NOT NULL, vault TEXT NOT NULL, founder TEXT NOT NULL,
  private_key TEXT NOT NULL, public_key TEXT NOT NULL,
  revision INTEGER NOT NULL, plan TEXT NOT NULL, interval TEXT NOT NULL,
  state TEXT NOT NULL, paid_through INTEGER NOT NULL, generation INTEGER NOT NULL CHECK (generation >= 1)
);
CREATE TABLE IF NOT EXISTS request_nonce (
  device TEXT, nonce TEXT, expires INTEGER NOT NULL, PRIMARY KEY (device, nonce)
) WITHOUT ROWID;
CREATE INDEX IF NOT EXISTS nonce_expiry ON request_nonce(expires);
CREATE TABLE IF NOT EXISTS file_manifest (
  hash TEXT PRIMARY KEY, bytes INTEGER NOT NULL, object TEXT NOT NULL UNIQUE
);
CREATE TABLE IF NOT EXISTS collect_object (
  object TEXT PRIMARY KEY
);
CREATE TABLE IF NOT EXISTS hosted_retirement (
  id INTEGER PRIMARY KEY CHECK (id = 1), account_hash TEXT NOT NULL, generation INTEGER NOT NULL CHECK (generation >= 1),
  hub_key TEXT, receipt TEXT, replay_until INTEGER NOT NULL, retired_at INTEGER NOT NULL,
  cleared INTEGER NOT NULL DEFAULT 0 CHECK (cleared IN (0, 1)),
  purge_after TEXT NOT NULL DEFAULT '', purge_failed INTEGER NOT NULL DEFAULT 0 CHECK (purge_failed IN (0, 1)),
  purge_not_before INTEGER NOT NULL DEFAULT 0
);
CREATE TABLE IF NOT EXISTS hosted_transfer (
  id INTEGER PRIMARY KEY CHECK (id = 1),
  move_id TEXT NOT NULL, direction TEXT NOT NULL, source TEXT NOT NULL, destination TEXT NOT NULL,
  state TEXT NOT NULL, member TEXT, member_key TEXT, checkpoint TEXT,
  file_items INTEGER NOT NULL DEFAULT 0, file_bytes INTEGER NOT NULL DEFAULT 0, deadline INTEGER
);
CREATE TABLE IF NOT EXISTS hosted_transfer_member (idx INTEGER PRIMARY KEY, record TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS hosted_transfer_file (hash TEXT PRIMARY KEY, bytes INTEGER NOT NULL, object TEXT NOT NULL UNIQUE);
CREATE TABLE IF NOT EXISTS hosted_outcome (
  move_id TEXT PRIMARY KEY, account_hash TEXT NOT NULL, vault TEXT NOT NULL, generation INTEGER NOT NULL,
  direction TEXT NOT NULL, result TEXT NOT NULL CHECK (result IN ('committed', 'refused')), evidence TEXT, computer TEXT,
  reason TEXT, recorded INTEGER NOT NULL CHECK (recorded IN (0, 1)), acknowledged INTEGER NOT NULL CHECK (acknowledged IN (0, 1)),
  released INTEGER NOT NULL CHECK (released IN (0, 1)), at INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS hosted_usage (
  id INTEGER PRIMARY KEY CHECK (id = 1),
  journal_bytes INTEGER NOT NULL CHECK (journal_bytes >= 0),
  file_bytes INTEGER NOT NULL CHECK (file_bytes >= 0)
);
INSERT OR IGNORE INTO hosted_usage VALUES (1, 0, 0);
CREATE TRIGGER IF NOT EXISTS hosted_journal_insert AFTER INSERT ON journal
WHEN NEW.body IS NOT NULL BEGIN
  UPDATE hosted_usage SET journal_bytes = journal_bytes + length(CAST(NEW.body AS BLOB)) WHERE id = 1;
END;
CREATE TRIGGER IF NOT EXISTS hosted_journal_delete AFTER DELETE ON journal
WHEN OLD.body IS NOT NULL BEGIN
  UPDATE hosted_usage SET journal_bytes = journal_bytes - length(CAST(OLD.body AS BLOB)) WHERE id = 1;
END;
CREATE TRIGGER IF NOT EXISTS hosted_file_insert AFTER INSERT ON file_manifest BEGIN
  UPDATE hosted_usage SET file_bytes = file_bytes + NEW.bytes WHERE id = 1;
END;
CREATE TRIGGER IF NOT EXISTS hosted_file_delete AFTER DELETE ON file_manifest BEGIN
  UPDATE hosted_usage SET file_bytes = file_bytes - OLD.bytes WHERE id = 1;
END;
CREATE TABLE IF NOT EXISTS file_note (
  hash TEXT PRIMARY KEY, put_at INTEGER NOT NULL, age_from INTEGER NOT NULL, unnamed_from INTEGER
);
CREATE TABLE IF NOT EXISTS file_sweep (
  id INTEGER PRIMARY KEY CHECK (id = 1), at INTEGER NOT NULL, head INTEGER NOT NULL, observed INTEGER NOT NULL
);
CREATE TRIGGER IF NOT EXISTS hosted_file_note_delete AFTER DELETE ON file_manifest BEGIN
  DELETE FROM file_note WHERE hash = OLD.hash;
END;
`;

// The Durable Object owns the SQL connection, transaction lifetime and provider-specific schema.
export function openJournal(storage, encodeSnapshot) {
  let transactionOpen = false;
  const query = (sql, ...args) => storage.sql.exec(sql, ...args).toArray();
  const one = (sql, ...args) => query(sql, ...args)[0];
  const db = {
    exec: query,
    close() {},
    prepare: (sql) => ({
      get: (...args) => one(sql, ...args),
      all: (...args) => query(sql, ...args),
      run: (...args) => {
        const cursor = storage.sql.exec(sql, ...args);
        cursor.toArray();
        return { changes: cursor.rowsWritten };
      },
    }),
  };
  const transact = (call) => {
    if (transactionOpen) return call();
    return storage.transactionSync(() => {
      transactionOpen = true;
      try {
        return call();
      } finally {
        transactionOpen = false;
      }
    });
  };
  const hub = new SqlHub(db, transact, {
    sharedDatabase: true,
    schemaVersion: 'worker-1',
    allowRecoveryReplacement: true,
    encodeSnapshot,
    // The snapshot row holds the R2 object's reference; the snapshot's size is the object's (vault.mjs, the bootstrap limit).
    snapshotSize: "json_extract(body, '$.bytes')",
  });
  transact(() => query(HOSTED_SCHEMA));
  return {
    hub,
    query,
    one,
    // A quota or seat refusal rolls back the Hub call and the policy writes together.
    atomic(call, { readOnly = false } = {}) {
      try {
        return transact(() => {
          const result = call();
          if (readOnly || result?.ok === false) throw new Rollback(result);
          return result;
        });
      } catch (error) {
        if (error instanceof Rollback) return error.answer;
        throw error;
      }
    },
    seats() {
      return one(`SELECT COUNT(*) AS seats FROM records
        WHERE idx IN (SELECT MAX(idx) FROM records GROUP BY json_extract(body, '$.device'))
          AND type <> 'member.revoke' AND json_extract(body, '$.role') = 'member'`).seats;
    },
    usage() {
      return one(`SELECT journal_bytes + file_bytes +
        COALESCE((SELECT json_extract(body, '$.bytes') FROM snapshot WHERE id = 1), 0)
        AS bytes FROM hosted_usage WHERE id = 1`).bytes;
    },
    journalBytes() {
      return one('SELECT journal_bytes FROM hosted_usage WHERE id = 1').journal_bytes;
    },
  };
}
