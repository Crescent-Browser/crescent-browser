// Copyright 2026 Crescent Authors. MIT License.
// The reference form of entry records (SPEC 6.15): one entry of a config file (one setting, one rule, one menu node, one command) as one `cfg.<kind>.<id>` row of the `settings` collection. This module
// says which keys are known, what the two shapes of a row are, how a row is read back, what one counts for, which command may write one, and the command that takes the place of one
// that is taken back. The C++ core (native/core/sync/entry_sync.* and entry_rows.*) must give the same answers for vectors/entry-records.json.
// Not here: what a person is asked, and what a computer remembers. That is each client's own (native/core/sync/entry_sync.h).
import { encode } from './cjson.mjs';
import { hex } from './b64.mjs';
import { sha256 } from './crypto.mjs';
import { LIMITS, applyCommand, newState, recordBytes, validateCommand } from './model.mjs';

export const ENTRY_LIMITS = { rowBytes: LIMITS.valueBytes, vaultBytes: 1024 * 1024 };
// The settings that sync, and no others.
export const SYNCED_SETTINGS = ['appearance.page_frame', 'appearance.favorite_columns', 'appearance.dim_unloaded', 'appearance.tab_size', 'appearance.tab_spacing', 'sidebar.side',
  'sidebar.edge_reveal', 'peek.size', 'peek.dim'];
const ENTRY_ID = /^[a-z0-9][a-z0-9_-]{0,47}$/;
const isEntryId = (id) => ENTRY_ID.test(id);
const KINDS = {
  set: (id) => SYNCED_SETTINGS.includes(id),
  rule: isEntryId,
  menu: (id) => id.length <= 48 && /^[a-z0-9_]+(\.[a-z0-9_]+){0,3}$/.test(id),
  panel: isEntryId,
  widget: isEntryId,
  mode: (id) => /^[a-z0-9][a-z0-9-]{0,31}$/.test(id) && id !== 'off',
  cmd: (id) => id.length <= 56 && /^user(\.[a-z0-9_]+)+$/.test(id),
};
const HASH = /^[0-9a-f]{64}$/;
const isObject = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
const exactly = (v, keys) => Object.keys(v).length === keys.length && keys.every((k) => Object.hasOwn(v, k));
// What a config file has no word for.
const holdsNull = (v) => v === null || (typeof v === 'object' && Object.values(v).some(holdsNull));

export const isEntryRowKey = (key) => typeof key === 'string' && key.startsWith('cfg.');
// "cfg.menu.tools.format" to { kind: 'menu', id: 'tools.format' }; null for a key that is not known.
export function parseEntryKey(key) {
  if (!isEntryRowKey(key)) return null;
  const rest = key.slice(4), dot = rest.indexOf('.');
  if (dot < 0) return null;
  const kind = rest.slice(0, dot), id = rest.slice(dot + 1);
  return Object.hasOwn(KINDS, kind) && KINDS[kind](id) ? { kind, id } : null;
}

// The version of an entry: of its value, not of the row.
export const entryVersion = (value) => hex(sha256(Buffer.from(encode(value))));
export const entryRow = (value) => ({ v: 1, value });
export const entryDeletionRow = (version) => ({ v: 1, deleted: true, hash: version });
// What a row that is sent counts for in the synced state (6.8). A row that is there may have another scope, or none: that one counts `recordBytes(key, value, scope)`.
export const entryRowBytes = (key, row) => recordBytes(key, row, 'all');

const valueFits = (kind, value) => (kind === 'set' ? typeof value === 'boolean' || typeof value === 'string' || Number.isSafeInteger(value) : isObject(value));
// What may travel: a widget only as a mod's line or hidden, and never with a program; a mode only with settings that sync and with such widgets; a panel only without `open_at_start`;
// a command only with what is listed here, no path, no program, no mode and no other command of the person's. Any other value is unsupported.
const widgetMayTravel = (w) => isObject(w) && !Object.hasOwn(w, 'exec') && ((Object.hasOwn(w, 'hidden') && w.hidden === true) || (Object.hasOwn(w, 'source') && typeof w.source === 'string' && w.source.startsWith('mod:')));
const modeMayTravel = (m) => (!Object.hasOwn(m, 'settings') || (isObject(m.settings) && Object.entries(m.settings).every(([section, keys]) => isObject(keys) && Object.keys(keys).every((k) => SYNCED_SETTINGS.includes(`${section}.${k}`)))))
  && (!Object.hasOwn(m, 'widget') || (isObject(m.widget) && Object.values(m.widget).every(widgetMayTravel)));
const opensNoPath = (v) => !isObject(v) || !Object.hasOwn(v, 'open') || !isObject(v.open) || !Object.hasOwn(v.open, 'path');
const namesOwnCommand = (id) => typeof id === 'string' && (id.startsWith('user.') || id.startsWith('crescent.'));
const stepMayTravel = (s) => !namesOwnCommand(s) && (!isObject(s) || (!Object.hasOwn(s, 'run') && !Object.hasOwn(s, 'mode') && !(Object.hasOwn(s, 'command') && namesOwnCommand(s.command)) && opensNoPath(s)));
const COMMAND_ACTIONS = ['url', 'open', 'steps'], COMMAND_MEMBERS = ['title', 'aliases', 'sites', 'notify', ...COMMAND_ACTIONS];
const commandMayTravel = (c) => isObject(c) && Object.keys(c).every((k) => COMMAND_MEMBERS.includes(k)) && COMMAND_ACTIONS.filter((k) => Object.hasOwn(c, k)).length === 1
  && opensNoPath(c) && (!Array.isArray(c.steps) || c.steps.every(stepMayTravel));
const TRAVELS = { widget: widgetMayTravel, mode: modeMayTravel, panel: (p) => isObject(p) && !Object.hasOwn(p, 'open_at_start'), cmd: commandMayTravel };
export const entryMayTravel = (kind, value) => !Object.hasOwn(TRAVELS, kind) || TRAVELS[kind](value);
function shapeOf(kind, row) {
  if (!isObject(row) || row.v !== 1) return 'unsupported';
  if (Object.hasOwn(row, 'value')) return exactly(row, ['v', 'value']) && valueFits(kind, row.value) && !holdsNull(row.value) && entryMayTravel(kind, row.value) ? 'live' : 'unsupported';
  return exactly(row, ['v', 'deleted', 'hash']) && row.deleted === true && typeof row.hash === 'string' && HASH.test(row.hash) ? 'deleted' : 'unsupported';
}
// One row: { kind: 'live', value, version } | { kind: 'deleted' } | { kind: 'unsupported' } (never taken, never written over) | { kind: 'unknown' } (its key is not known: ignored).
// Rows are untrusted input. `scope`: the row's; undefined when it has none.
export function readEntryRow(key, row, scope) {
  const parsed = parseEntryKey(key);
  if (!parsed) return { kind: 'unknown' };
  const kind = scope === 'all' ? shapeOf(parsed.kind, row) : 'unsupported';
  return kind === 'live' ? { kind, value: row.value, version: entryVersion(row.value) } : { kind };
}

const ACTOR = { type: 'user', name: 'entry-sync' };
const whole = (id, ops) => ({ v: 2, id, actor: { ...ACTOR }, cause: id, ops });
// The one command that writes a row.
export const entryPut = (id, key, row) => whole(id, [{ op: 'collection.put', collection: 'settings', key, value: row, scope: 'all' }]);

// The ops a joined desktop may send of these rows: exactly one put of a known key, in one of the two shapes, that no reducer refuses (its size and nesting, 6.4).
export function entryOpsAllowed(ops) {
  if (!Array.isArray(ops) || ops.length !== 1) return false;
  const [op] = ops;
  if (!isObject(op) || !exactly(op, ['op', 'collection', 'key', 'value', 'scope']) || op.op !== 'collection.put' || op.collection !== 'settings') return false;
  if (!['live', 'deleted'].includes(readEntryRow(op.key, op.value, op.scope).kind)) return false;
  return applyCommand(newState(), whole('x', ops), { seq: 1 }).conflicts.length === 0;
}
// The whole command: those ops, and everything beside them is always the same.
export const entryPutAllowed = (command) => validateCommand(command) && entryOpsAllowed(command.ops) && encode(command) === encode(entryPut(command.id, command.ops[0].key, command.ops[0].value));

// Whether `row` may be written over one that counts `bytesNow` in the state (0: none). A rule for who sends: nothing else checks the limit of all rows. size: { entryBytes: every `cfg.` row, stateBytes: the whole state, stateBudget }.
export function entryFits(size, bytesNow, key, row) {
  const growth = entryRowBytes(key, row) - bytesNow;
  if (growth <= 0) return true;
  if (size.stateBytes + growth > size.stateBudget) return false;
  return Object.hasOwn(row, 'deleted') || size.entryBytes + growth <= ENTRY_LIMITS.vaultBytes;
}

// The command with no effect that is sealed in the place of the command `id` when that is taken back (3.3): the deletion of the tenth part of a theme. A theme has at most nine, 0 to 8
// (6.11), so nobody writes that row, also where a theme with this very id is there. The head would not do: it is a valid key of a theme, and deleting it would delete the theme.
export const entryTakenBackKey = (id) => `theme.${hex(sha256(Buffer.from(`crescent/entry-taken-back/${id}`))).slice(0, 32)}:9`;
export const entryTakenBack = (id) => whole(id, [{ op: 'collection.delete', collection: 'settings', key: entryTakenBackKey(id) }]);
export const isEntryTakenBack = (command) => validateCommand(command) && encode(command) === encode(entryTakenBack(command.id));
