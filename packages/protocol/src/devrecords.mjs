// Copyright 2026 Crescent Authors. MIT License.
// The reference form of computer records (SPEC 6.14): one `dev.<device id>` row of the `settings` collection for each desktop that has turned a config sync switch on. This module says
// what a row is, how rows are read back, which op a joined desktop may send for its own row, and when a computer writes. The C++ core (native/core/sync/dev_record.*) must give the same
// answers for vectors/dev-records.json. A record never raises `minReaderVersion` (it stays 2) and never adds a scope (`all`).
import { encode } from './cjson.mjs';
import { ID22 } from './ids.mjs';

export const DEV_LIMITS = { nameBytes: 64, switches: 8, switchChars: 16, cfgMax: 999, configLevel: 1, deviceIdChars: 22 };
export const DEV_OS = ['macos', 'linux', 'windows'];
const SWITCH = /^[a-z]{1,16}$/;
const isObject = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
const exactly = (v, keys) => Object.keys(v).length === keys.length && keys.every((k) => Object.hasOwn(v, k));

// "dev.<device id>" or null: exactly the prefix and a device id (22 characters of the base64url alphabet), nothing after it.
export function parseDevKey(key) {
  if (typeof key !== 'string' || !key.startsWith('dev.')) return null;
  const device = key.slice(4);
  return ID22.test(device) ? device : null;
}
export const devKey = (device) => (typeof device === 'string' && ID22.test(device) ? `dev.${device}` : null);

// A record that may travel: { os, name, cfg, on }. null when it can, else why not.
export function devRecordProblem(record) {
  if (!isObject(record)) return 'BAD_RECORD';
  if (!DEV_OS.includes(record.os)) return 'BAD_OS';
  const { name } = record;
  // 1 to 64 bytes of well-formed UTF-8, and no control character (U+0000 to U+001F, U+007F)
  if (typeof name !== 'string' || !name.isWellFormed() || Buffer.byteLength(name) < 1 || Buffer.byteLength(name) > DEV_LIMITS.nameBytes || /[\x00-\x1f\x7f]/.test(name)) return 'BAD_NAME';
  if (!Number.isInteger(record.cfg) || record.cfg < 1 || record.cfg > DEV_LIMITS.cfgMax) return 'BAD_CFG';
  const { on } = record;
  if (!Array.isArray(on) || on.length > DEV_LIMITS.switches || !on.every((s) => typeof s === 'string' && SWITCH.test(s))) return 'BAD_SWITCHES';
  if (!on.every((s, i) => i === 0 || on[i - 1] < s)) return 'BAD_SWITCHES'; // sorted, no name twice
  return null;
}
export function devRecordValue(record) {
  const problem = devRecordProblem(record);
  if (problem) throw new Error(`BAD_RECORD: ${problem}`);
  return { v: 1, os: record.os, name: record.name, cfg: record.cfg, on: [...record.on] };
}

// One row's value: { kind: 'live', record } | { kind: 'newer' } (an integer v other than 1: ignored, never overwritten) | { kind: 'broken' }.
export function readDevRecord(value) {
  if (!isObject(value) || !Number.isInteger(value.v)) return { kind: 'broken' };
  if (value.v !== 1) return { kind: 'newer' };
  if (!exactly(value, ['v', 'os', 'name', 'cfg', 'on'])) return { kind: 'broken' };
  const record = { os: value.os, name: value.name, cfg: value.cfg, on: value.on };
  return devRecordProblem(record) ? { kind: 'broken' } : { kind: 'live', record: { ...record, on: [...record.on] } };
}

// The scope of a configRecords row `{ value, scope? }`, or null when `row` is the value itself (it carries `v`, or it is not that shape). Only "all" is used. "" is a missing scope.
function answerScope(row) {
  if (!isObject(row) || !Object.hasOwn(row, 'value') || Object.hasOwn(row, 'v')) return null;
  return typeof row.scope === 'string' ? row.scope : '';
}

// {"dev.<device>": value, ...} to { "<device>": {kind, record?} }. Keys that are not exactly dev.<device id> are left out. A bare value is the record itself. A row of the
// configRecords answer is `{ value, scope }`: only scope "all" is this record. A `phones` scope, or a missing scope, is broken when the value would otherwise be live. A later format
// stays one, whichever scope it has, so it is still never overwritten.
export function readDevRecords(records) {
  const out = {};
  for (const [key, row] of Object.entries(records)) {
    const device = parseDevKey(key);
    if (!device) continue;
    const scope = answerScope(row);
    const read = readDevRecord(scope === null ? row : row.value);
    out[device] = scope !== null && scope !== 'all' && read.kind === 'live' ? { kind: 'broken' } : read;
  }
  return out;
}
// The rows a reader may use: live ones of active members.
export function activeDevRecords(read, members) {
  return Object.fromEntries(Object.entries(read).filter(([device, r]) => r.kind === 'live' && members.includes(device)).map(([device, r]) => [device, r.record]));
}

// The command a computer sends for its own row: one op, alone.
export function devPutCommand(device, record) {
  const key = devKey(device);
  if (!key) throw new Error('BAD_RECORD: not a device id');
  return { actor: { type: 'user', name: 'config-sync' }, ops: [{ op: 'collection.put', collection: 'settings', key, value: devRecordValue(record), scope: 'all' }] };
}

// What a joined desktop may send: exactly one op, a put of its own row, scope all, nothing else.
export function devOpsAllowed(ops, self) {
  if (!Array.isArray(ops) || ops.length !== 1 || devKey(self) === null) return false;
  const [op] = ops;
  if (!isObject(op) || !exactly(op, ['op', 'collection', 'key', 'value', 'scope'])) return false;
  return op.op === 'collection.put' && op.collection === 'settings' && op.scope === 'all' && op.key === devKey(self) && readDevRecord(op.value).kind === 'live';
}

// When a computer writes its own row. `self`: { os, name }. `switches`: the names of the switches on. `inVault`: what the vault holds for this computer: null (no row) or a reading.
// Returns the record to write, or null.
export function wantedDevRecord(self, switches, inVault) {
  if (inVault?.kind === 'newer') return null; // a later format is never overwritten
  const live = inVault?.kind === 'live';
  if (switches.length === 0 && !live) return null; // never opted in; or a broken row, which is ignored and not written over while no switch is on
  const wanted = { os: self.os, name: self.name, cfg: DEV_LIMITS.configLevel, on: [...new Set(switches)].sort() };
  if (devRecordProblem(wanted)) return null;
  return live && encode(devRecordValue(inVault.record)) === encode(devRecordValue(wanted)) ? null : wanted;
}
