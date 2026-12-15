// Copyright 2026 Crescent Authors. MIT License.
import { DatabaseSync } from 'node:sqlite';
import { SqlHub } from './sql-hub.mjs';
export { HubDatabaseError, SCHEMA_VERSION } from './sql-hub.mjs';

export class SqliteHub extends SqlHub {
  // A file, or ':memory:' for a Hub that does not outlive this object. hostedService: this Hub is Crescent Cloud's side of
  // every hosting transfer it takes part in (sql-hosting.mjs, decision 6); a personal Hub leaves it false.
  constructor(path = ':memory:', { hostedService = false } = {}) {
    const db = new DatabaseSync(path);
    try {
      db.exec('PRAGMA busy_timeout = 5000; PRAGMA journal_mode = WAL; PRAGMA synchronous = FULL; PRAGMA foreign_keys = ON;');
    } catch (error) {
      try { db.close(); } catch { /* Preserve the connection setup failure. */ }
      throw error;
    }
    super(db, (callback) => {
      db.exec('BEGIN IMMEDIATE');
      try {
        const result = callback();
        db.exec('COMMIT');
        return result;
      } catch (error) {
        try { db.exec('ROLLBACK'); } catch { /* SQLite may already have rolled back. */ }
        throw error;
      }
    }, { hostedService });
  }
}
