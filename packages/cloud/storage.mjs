// Copyright 2026 Crescent Authors. MIT License.
import { DatabaseSync } from 'node:sqlite';
import { existsSync, openSync, closeSync } from 'node:fs';
import { createHash } from 'node:crypto';
import { join } from 'node:path';
import { SqlHub } from '../hub/sql-hub.mjs';

const HOSTED_SCHEMA = 'hosted-1';
const SCHEMA = `
CREATE TABLE hosted_account (
  id INTEGER PRIMARY KEY CHECK (id = 1),
  owner TEXT NOT NULL,
  revision INTEGER NOT NULL DEFAULT 0,
  plan TEXT,
  interval TEXT,
  state TEXT,
  paid_through INTEGER,
  used_bytes INTEGER NOT NULL DEFAULT 0 CHECK (used_bytes >= 0)
);
`;

// Charge logical retained payloads once, independently of SQLite pages/WAL and security metadata.
// SQLite's recursive triggers make a snapshot REPLACE fire the DELETE trigger for the displaced row.
function accountingTriggers() {
  return ['journal', 'snapshot', 'blobs'].flatMap((table) => [
    ['INSERT', 'COALESCE(length(CAST(NEW.body AS BLOB)), 0)'],
    ['UPDATE OF body', 'COALESCE(length(CAST(NEW.body AS BLOB)), 0) - COALESCE(length(CAST(OLD.body AS BLOB)), 0)'],
    ['DELETE', '-COALESCE(length(CAST(OLD.body AS BLOB)), 0)'],
  ].map(([event, delta]) => `
    CREATE TRIGGER hosted_${table}_${event.split(' ')[0].toLowerCase()} AFTER ${event} ON ${table}
    BEGIN
      UPDATE hosted_account SET used_bytes = used_bytes + (${delta}) WHERE id = 1;
    END;
  `)).join('');
}

function validateAccountId(accountId) {
  if (typeof accountId !== 'string' || !/^[A-Za-z0-9_-]{1,128}$/.test(accountId)) {
    throw new TypeError('expected a stable, opaque hosted account ID');
  }
  return accountId;
}

// Active Recovery Kits, counted the same way.
export function activeRecovery(db) {
  return db.prepare(`
    SELECT COUNT(*) AS kits FROM records
    WHERE idx IN (SELECT MAX(idx) FROM records GROUP BY json_extract(body, '$.device'))
      AND type <> 'member.revoke' AND json_extract(body, '$.role') = 'recovery'
  `).get().kits;
}

export function activeSeats(db) {
  // Each device is added once, and its last record is either its enrollment or its revocation.
  return db.prepare(`
    SELECT COUNT(*) AS seats FROM records
    WHERE idx IN (SELECT MAX(idx) FROM records GROUP BY json_extract(body, '$.device'))
      AND type <> 'member.revoke' AND json_extract(body, '$.role') = 'member'
  `).get().seats;
}

// All operations on one account resolve to the same file. Different processes share the same SQLite writer lock.
export function withAccount(directory, accountId, { create = false, readOnly = false } = {}, run) {
  validateAccountId(accountId);
  const path = join(directory, `${createHash('sha256').update(accountId).digest('hex')}.sqlite`);
  if (!create && !existsSync(path)) return null;
  if (create) closeSync(openSync(path, 'a', 0o600));
  const db = new DatabaseSync(path);
  let closedByHub = false;
  try {
    db.exec('PRAGMA busy_timeout = 5000; PRAGMA journal_mode = WAL; PRAGMA synchronous = FULL; PRAGMA foreign_keys = ON; PRAGMA recursive_triggers = ON;');
    db.exec('BEGIN IMMEDIATE');
    let rollback = readOnly;
    const rollbackResult = () => { rollback = true; };
    const savepoint = (fn) => {
      db.exec('SAVEPOINT hub_call');
      try {
        const result = fn();
        db.exec('RELEASE hub_call');
        return result;
      } catch (error) {
        db.exec('ROLLBACK TO hub_call; RELEASE hub_call');
        throw error;
      }
    };
    const newAccount = !db.prepare("SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = 'hub_meta'").get();
    if (newAccount && !create) {
      db.exec('ROLLBACK');
      return null;
    }
    let hub;
    try {
      hub = new SqlHub(db, savepoint, { schemaVersion: HOSTED_SCHEMA, allowRecoveryReplacement: true, hostedService: true });
    } catch (error) {
      // SqlHub closes its adapter if initialization fails.
      closedByHub = true;
      throw error;
    }
    if (newAccount) {
      db.exec(SCHEMA);
      db.prepare('INSERT INTO hosted_account (id, owner) VALUES (1, ?)').run(accountId);
      db.exec(accountingTriggers());
    }
    const account = db.prepare('SELECT * FROM hosted_account WHERE id = 1').get();
    if (account?.owner !== accountId) throw new Error('hosted database belongs to a different account');
    const answer = run({ hub, db, account, rollback: rollbackResult });
    db.exec(rollback || answer?.ok === false ? 'ROLLBACK' : 'COMMIT');
    return answer;
  } finally {
    // Closing an open transaction rolls back any pending writes from an exception.
    if (!closedByHub) db.close();
  }
}
