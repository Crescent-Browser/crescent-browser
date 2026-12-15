// Copyright 2026 Crescent Authors. MIT License.
// The hosted vault's sweep of unused saved-page files (SPEC 8.8): the desktop Hub's rule (native/core/sync hub.cc
// PlanBlobSweep, desktop.cc SweepFiles), with the stored files the tree does not name reported by a member, because the
// vault cannot read sealed commands.
import { ProtocolError } from '../../protocol/src/envelope.mjs';
import { fail } from './transport.mjs';

const HOUR = 60 * 60 * 1000;
// The same constants as the desktop Hub (hub.h kUnusedFileGraceMs, kFileSweepMaxStepMs; publisher.h kFileSweepEverySeconds).
export const UNUSED_FILE_GRACE_MS = 30 * 24 * HOUR;
export const FILE_SWEEP_MAX_STEP_MS = 12 * HOUR;
export const FILE_SWEEP_EVERY_MS = 6 * HOUR;
// A report lists stored files no node names. Those are bounded by the vault's file quota, not by the tree, so a report may
// not hold them all: 4 MiB of JSON holds about 62,000 hashes, and the reporter lists the first that fit in hash order
// (SPEC 8.8). The same limit is `bodyLimits.sweepPost` in vectors/transport.json (sweep.test.mjs checks the two agree).
export const MAX_SWEEP_HTTP = 4 * 1024 * 1024;

const HASH = /^[0-9a-f]{64}$/;
const PAGE = 1000;
const clamp = (value, low, high) => Math.max(low, Math.min(value, high));
const count = (value) => Number.isSafeInteger(value) && value >= 0;

// The vault's SQLite (journal.mjs HOSTED_SCHEMA), kept with the journal and never part of a checkpoint:
// - file_note: one row per stored file. put_at is the vault's clock at the last put until a sweep has counted it (then 0).
//   age_from and unnamed_from are readings of the observed clock below: the file's observed age is observed - age_from,
//   and while unnamed_from is set (no node named it at the last sweep) its observed unnamed time is observed - unnamed_from.
// - file_sweep: the vault's clock at the last sweep (at), the journal head it swept at (head), and the observed clock
//   (observed): the sum of the steps every sweep has counted. A note holds readings of that clock rather than durations,
//   so a sweep writes only the notes whose state changes instead of every stored file's. It decides exactly what the
//   desktop's PlanBlobSweep decides, which adds each step to every note (sweep.test.mjs compares the two).
// A row of file_manifest that goes (DELETE /v2/blob, a sweep, an inbound move's manifest swap, retirement) takes its
// note with it (trigger hosted_file_note_delete). An inbound move's activation also clears file_sweep (hosting.mjs), so
// a vault made by a move starts with no notes and no sweep.

// The step a sweep counts: nothing at the first, nothing for a clock set back, at most 12 hours.
export const sweepStep = (previous, now) => previous > 0 ? clamp(now - previous, 0, FILE_SWEEP_MAX_STEP_MS) : 0;

// A sweep is due once 6 hours have passed on the vault's clock since the last one (or there was none, or the clock was
// set back past it). Several members may report; the first that is due wins.
const dueIn = (at, now) => (at === 0 || now < at) ? 0 : Math.max(0, at + FILE_SWEEP_EVERY_MS - now);

// A put, whether or not the file was there, says a device has the file and is about to name it: its observed age starts
// again and what was found unnamed is forgotten. Called inside the put's transaction.
export function notePut(store, hash, now) {
  store.query(`INSERT INTO file_note (hash, put_at, age_from, unnamed_from) VALUES (?, ?, 0, NULL)
    ON CONFLICT (hash) DO UPDATE SET put_at = excluded.put_at, age_from = 0, unnamed_from = NULL`, hash, now);
}

// POST /v2/sweep {since, head, unnamed: [hash...], touchedAll?}. `since` is the lastSweepHead the reporter read from
// GET /v2/sweep; `unnamed` lists stored files that no node names at `head` and that no entry after `since` up to `head`
// named. A stored file not listed counts as named, so a hash the reporter left out, or a file put after it listed the
// vault's files, is kept. `touchedAll` says the reporter cannot account for those entries: every file counts as named.
export function checkSweepReport(body) {
  const { since, head, unnamed, touchedAll = false, ...rest } = body ?? {};
  if (Object.keys(rest).length || !count(since) || !count(head) || !Array.isArray(unnamed) ||
      typeof touchedAll !== 'boolean' || !unnamed.every((hash) => typeof hash === 'string' && HASH.test(hash)))
    throw new ProtocolError('BAD_REQUEST', 'a sweep report is {since, head, unnamed: [64 lower-case hex], touchedAll?}');
  const listed = new Set(unnamed);
  if (listed.size !== unnamed.length) throw new ProtocolError('BAD_REQUEST', 'a sweep report lists a hash twice');
  return { since, head, unnamed: listed, touchedAll };
}

export class FileSweep {
  constructor(store) {
    this.store = store;
  }

  last() {
    return this.store.one('SELECT at, head, observed FROM file_sweep WHERE id = 1') ?? { at: 0, head: 0, observed: 0 };
  }

  #journal() {
    return this.store.one('SELECT head, compacted_through FROM hub_state WHERE id = 1');
  }

  // GET /v2/sweep: the head to report at, the `since` to report with, and when the next sweep is due. Never due while a
  // move of the vault is under way (`moving`).
  status(now, { moving = false } = {}) {
    const { head, compacted_through: compactedThrough } = this.#journal();
    const last = this.last();
    const nextDueInMs = dueIn(last.at, now);
    return { ok: true, head, compactedThrough, lastSweepHead: last.head, due: !moving && nextDueInMs === 0, nextDueInMs,
      ...(moving ? { moving } : {}) };
  }

  // The refusals that need no write, in this order: NOT_DUE within 6 hours of the last sweep (so a member that lost the
  // race does not list the files again for nothing); CHANGED when `head` is not the vault's head or `since` is not the
  // last sweep's head; NOT_SYNCED when the reporter has not acknowledged `head` (nothing unapplied is acknowledged, 7.2
  // and 7.4), so its replica has not applied every entry the report must account for. One row read.
  check({ since, head }, device, now) {
    const last = this.last();
    if (dueIn(last.at, now)) return fail('NOT_DUE');
    if (head !== this.#journal().head || since !== last.head) return fail('CHANGED');
    const acked = this.store.one('SELECT seq FROM acks WHERE device = ?', device)?.seq ?? 0;
    return acked >= head ? null : fail('NOT_SYNCED');
  }

  // One sweep, in the caller's transaction (inside VaultObjects.run, after the move and membership checks). A deleted
  // file's manifest row and note go and its object is queued for collection in the same transaction.
  run(report, device, now) {
    const refused = this.check(report, device, now);
    if (refused) return refused;
    const { store } = this;
    const last = this.last();
    // The reporter's doubt (touchedAll), or a last sweep head past the journal's head (a journal that went back: the
    // entries the head names are not the ones it was read at), counts every file as named at this sweep.
    const allNamed = report.touchedAll || last.head > report.head;
    const step = sweepStep(last.at, now);
    const observed = last.observed + step;
    let stored = 0, named = 0, unnamed = 0, deleted = 0;
    for (let after = ''; ;) {
      const files = store.query(`SELECT m.hash, m.object, n.hash IS NOT NULL AS noted, n.put_at, n.age_from, n.unnamed_from
        FROM file_manifest m LEFT JOIN file_note n ON n.hash = m.hash WHERE m.hash > ? ORDER BY m.hash LIMIT ?`, after, PAGE);
      if (!files.length) break;
      after = files.at(-1).hash;
      for (const file of files) {
        stored++;
        let ageFrom = file.age_from;
        let unnamedFrom = file.unnamed_from;
        let changed = false;
        if (!file.noted) {
          // No note (kept before notes existed, or on a vault made by a move): put now, nothing counted.
          ageFrom = observed;
          unnamedFrom = null;
          changed = true;
        } else if (file.put_at !== 0) {
          // Put since the last sweep: only the part of this step after the put counts.
          ageFrom = observed - (file.put_at > last.at ? clamp(now - file.put_at, 0, step) : step);
          changed = true;
        }
        if (allNamed || !report.unnamed.has(file.hash)) {
          named++;
          if (unnamedFrom !== null) changed = true;
          unnamedFrom = null;
        } else if (unnamedFrom === null) {
          // First found unnamed: its 30 days start at this sweep.
          unnamed++;
          unnamedFrom = observed;
          changed = true;
        } else if (observed - unnamedFrom >= UNUSED_FILE_GRACE_MS && observed - ageFrom >= UNUSED_FILE_GRACE_MS) {
          // The note goes with the manifest row (trigger hosted_file_note_delete).
          store.query('DELETE FROM file_manifest WHERE hash = ?', file.hash);
          store.query('INSERT OR IGNORE INTO collect_object VALUES (?)', file.object);
          deleted++;
          continue;
        } else {
          unnamed++;
        }
        if (changed) {
          store.query(`INSERT INTO file_note (hash, put_at, age_from, unnamed_from) VALUES (?, 0, ?, ?)
            ON CONFLICT (hash) DO UPDATE SET put_at = 0, age_from = excluded.age_from, unnamed_from = excluded.unnamed_from`,
          file.hash, ageFrom, unnamedFrom);
        }
      }
    }
    store.query(`INSERT INTO file_sweep (id, at, head, observed) VALUES (1, ?, ?, ?)
      ON CONFLICT (id) DO UPDATE SET at = excluded.at, head = excluded.head, observed = excluded.observed`,
    now, report.head, observed);
    return { ok: true, stored, named, unnamed, deleted, head: report.head, allNamed };
  }
}
