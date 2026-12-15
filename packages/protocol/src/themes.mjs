// Copyright 2026 Crescent Authors. MIT License.
// The reference form of theme records (SPEC 6.11): how a theme's files become records of the `settings` collection, how records are read back, and which ops a
// joined desktop may send for them. The C++ core (native/core/sync/theme_sync.*) must give the same bytes for vectors/theme-records.json.
// One rule is not here: a client also refuses a theme whose crescent.toml or colors.toml does not parse as TOML (this package has no TOML parser).
import { encode, parse, setOwn } from './cjson.mjs';
import { b64, hex, unb64 } from './b64.mjs';
import { sha256 } from './crypto.mjs';

export const THEME_LIMITS = { payloadBytes: 24 * 1024, partChars: 4000, parts: 9, themes: 64, totalBytes: 1024 * 1024 };
export const RESERVED_THEME_IDS = ['prism', 'afterglow', 'lumen', 'eclipse', 'meridian', 'omarchy'];
const KEY = /^theme\.([a-z0-9][a-z0-9-]{0,31})(?::([0-9]))?$/;
const HASH = /^[0-9a-f]{64}$/;
const PIECE = /^[A-Za-z0-9+/=]+$/;
const isObject = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
const exactly = (v, keys) => Object.keys(v).length === keys.length && keys.every((k) => Object.hasOwn(v, k));

export function parseThemeKey(key) {
  const m = KEY.exec(key);
  return m && !RESERVED_THEME_IDS.includes(m[1]) ? { id: m[1], part: m[2] === undefined ? -1 : Number(m[2]) } : null;
}

// content: {colors?: text of colors.toml, toml?: text of crescent.toml, light?: true when there is a light.mode}
export function themeContentProblem(content) {
  const files = [content.colors, content.toml].filter((f) => f !== undefined);
  if (!files.length) return 'NO_FILES';
  if (files.some((f) => f.includes('\0') || !f.isWellFormed())) return 'NOT_TEXT';
  if (Buffer.byteLength(themePayload(content)) > THEME_LIMITS.payloadBytes) return 'TOO_LARGE';
  return null;
}
export function themePayload(content) {
  const object = {};
  if (content.colors !== undefined) object.colors = content.colors;
  if (content.light) object.light = true;
  if (content.toml !== undefined) object.toml = content.toml;
  return encode(object);
}
export const themeHash = (content) => hex(sha256(Buffer.from(themePayload(content))));

const putOp = (key, value) => ({ op: 'collection.put', collection: 'settings', key, value, scope: 'all' });
const deleteOp = (key) => ({ op: 'collection.delete', collection: 'settings', key });
const command = (ops) => ({ actor: { type: 'user', name: 'theme-sync' }, ops });

// The head and the parts of one theme.
export function themeRecords(id, content) {
  const payload = Buffer.from(themePayload(content));
  const text = b64(payload);
  const parts = Math.ceil(text.length / THEME_LIMITS.partChars);
  const records = { [`theme.${id}`]: { v: 1, hash: themeHash(content), bytes: payload.length, parts } };
  for (let i = 0; i < parts; i++) records[`theme.${id}:${i}`] = text.slice(i * THEME_LIMITS.partChars, (i + 1) * THEME_LIMITS.partChars);
  return records;
}
// `present`: the part numbers the vault has rows for now. One command, so a theme changes at one place in the journal.
export function themePutCommand(id, content, present = []) {
  const records = themeRecords(id, content);
  const parts = records[`theme.${id}`].parts;
  const ops = Object.entries(records).map(([key, value]) => putOp(key, value));
  for (const i of [...present].sort((a, b) => a - b)) if (i >= parts) ops.push(deleteOp(`theme.${id}:${i}`));
  return command(ops);
}
export function themeDeleteCommand(id, hash, present = []) {
  const ops = [putOp(`theme.${id}`, { v: 1, deleted: true, hash })];
  for (const i of [...present].sort((a, b) => a - b)) ops.push(deleteOp(`theme.${id}:${i}`));
  return command(ops);
}

function readHead(value) {
  if (!isObject(value) || !Number.isInteger(value.v)) return { kind: 'broken' };
  if (value.v !== 1) return { kind: 'newer' };
  if (typeof value.hash !== 'string' || !HASH.test(value.hash)) return { kind: 'broken' };
  if (Object.hasOwn(value, 'deleted')) return exactly(value, ['v', 'deleted', 'hash']) && value.deleted === true ? { kind: 'deleted', hash: value.hash } : { kind: 'broken' };
  const inRange = (n, max) => Number.isInteger(n) && n >= 1 && n <= max;
  if (!exactly(value, ['v', 'hash', 'bytes', 'parts']) || !inRange(value.bytes, THEME_LIMITS.payloadBytes) || !inRange(value.parts, THEME_LIMITS.parts)) return { kind: 'broken' };
  return { kind: 'live', hash: value.hash, bytes: value.bytes, parts: value.parts };
}
const piece = (v) => typeof v === 'string' && v.length <= THEME_LIMITS.partChars && PIECE.test(v);

function readLive(head, rows) {
  let text = '';
  for (let i = 0; i < head.parts; i++) {
    if (!piece(rows.parts.get(i))) return null;
    text += rows.parts.get(i);
  }
  let payload, object;
  try {
    payload = unb64(text, { exact: head.bytes });
    if (hex(sha256(payload)) !== head.hash) return null;
    object = parse(payload);
    if (!isObject(object) || encode(object) !== payload.toString('utf8')) return null;
  } catch {
    return null;
  }
  for (const [key, value] of Object.entries(object)) {
    if (!((key === 'colors' || key === 'toml') && typeof value === 'string') && !(key === 'light' && value === true)) return null;
  }
  return themeContentProblem(object) ? null : object;
}

// {"theme.<id>": value, ...} to {"<id>": {kind, parts, hash?, bytes?, content?}}. kind: none | broken | newer | live | deleted. Records are untrusted input.
export function readThemeRecords(records) {
  const rows = new Map();
  for (const [key, value] of Object.entries(records)) {
    const parsed = parseThemeKey(key);
    if (!parsed) continue;
    if (!rows.has(parsed.id)) rows.set(parsed.id, { head: undefined, parts: new Map() });
    if (parsed.part < 0) rows.get(parsed.id).head = value;
    else rows.get(parsed.id).parts.set(parsed.part, value);
  }
  const out = {};
  for (const [id, theme] of rows) {
    const parts = [...theme.parts.keys()].sort((a, b) => a - b);
    let record = { kind: 'none', parts };
    if (theme.head !== undefined) {
      const head = readHead(theme.head);
      if (head.kind === 'live') {
        const content = readLive(head, theme);
        record = content ? { kind: 'live', parts, hash: head.hash, bytes: head.bytes, content } : { kind: 'broken', parts };
      } else if (head.kind === 'deleted') record = { kind: 'deleted', parts, hash: head.hash };
      else record = { kind: head.kind, parts };
    }
    setOwn(out, id, record);
  }
  return out;
}

// What a joined desktop may send of `settings`: theme ops only, every one of exactly these shapes.
export function themeOpsAllowed(ops) {
  if (!Array.isArray(ops) || !ops.length) return false;
  return ops.every((op) => {
    if (!isObject(op) || op.collection !== 'settings' || typeof op.key !== 'string') return false;
    const key = parseThemeKey(op.key);
    if (!key) return false;
    if (op.op === 'collection.delete') return exactly(op, ['op', 'collection', 'key']);
    if (op.op !== 'collection.put' || !exactly(op, ['op', 'collection', 'key', 'value', 'scope']) || op.scope !== 'all') return false;
    if (key.part < 0) return ['live', 'deleted'].includes(readHead(op.value).kind);
    return key.part < THEME_LIMITS.parts && piece(op.value);
  });
}
