// Copyright 2026 Crescent Authors. MIT License.
// The reference form of site icon records (SPEC 6.12): the keys, values and canonical page address of the icons of pinned pages and Favorites, how records are read back, and which ops a
// joined desktop may send for them. The C++ core (native/core/sync/icon_sync.*) must give the same bytes for vectors/icon-records.json.
// One rule is not here: a client also decodes the PNG (in a sandbox) and refuses one that does not decode to exactly 32 x 32 pixels; this package has no image decoder.
import { encode, setOwn } from './cjson.mjs';
import { b64, hex, unb64 } from './b64.mjs';
import { sha256 } from './crypto.mjs';
import { LIMITS } from './model.mjs';

export const ICON_LIMITS = {
  size: 32,
  valueBytes: 4096, // a `settings` value (6.4)
  pngBytes: 3051, // the most a value of 4096 bytes can hold: (4096 - 26) / 4 * 3 bytes of PNG
  pages: 2048, // `iconpage.` records in a vault
  images: 1024, // `icon.` records in a vault
  payloadBytes: 3 * 1024 * 1024, // the PNG bytes of the `icon.` records together
  commandBytes: 128 * 1024 - 4096, // what a client puts in one command: the rest is the envelope's
  ops: 256,
  stateHeadroomBytes: 2 * 1024 * 1024, // icons never take the synced state past its budget (6.8) less this
  urlBytes: 8192,
  graceDays: 7,
};
// The most a client lets the synced state grow to by writing icons (SPEC 6.12): the budget less the headroom that is kept for what a person does.
export const iconStateCeiling = (budget = LIMITS.stateBudget) => budget - ICON_LIMITS.stateHeadroomBytes;
const IMAGE_KEY = /^icon\.([0-9a-f]{32})$/;
const PAGE_KEY = /^iconpage\.([0-9a-f]{32})$/;
const HEX32 = /^[0-9a-f]{32}$/;
const PROFILE = /^[A-Za-z0-9_-]{1,128}$/;
const PNG_SIGNATURE = Buffer.from('89504e470d0a1a0a', 'hex');
const isObject = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
const exactly = (v, keys) => Object.keys(v).length === keys.length && keys.every((k) => Object.hasOwn(v, k));
const hex32 = (...parts) => hex(sha256(...parts)).slice(0, 32);

// ---- The page's address ----

// The address of a saved page as the records know it, or null when it has none (SPEC 6.12): http or https only; the user name and password and the fragment are left out, the query
// stays; scheme and host are lower case (ASCII letters only), the default port goes, an empty path is "/". Pure string work on the bytes as saved: no percent-decoding, no dot
// segments, no IDNA, so any two implementations agree.
export function canonicalIconUrl(url) {
  if (typeof url !== 'string' || !url.isWellFormed()) return null;
  const bytes = Buffer.byteLength(url, 'utf8');
  if (bytes < 1 || bytes > ICON_LIMITS.urlBytes) return null;
  for (const b of Buffer.from(url, 'utf8')) if (b <= 0x20 || b === 0x7f || b === 0x5c) return null; // controls, space, DEL and a backslash: browsers read these in their own ways
  const m = /^(https?):\/\/(.*)$/is.exec(url);
  if (!m) return null;
  const scheme = m[1].toLowerCase();
  const rest = m[2];
  const end = rest.search(/[/?#]/);
  let authority = end < 0 ? rest : rest.slice(0, end);
  const tail = end < 0 ? '' : rest.slice(end);
  const at = authority.lastIndexOf('@');
  if (at >= 0) authority = authority.slice(at + 1);
  let host = authority;
  let port = '';
  if (authority.startsWith('[')) {
    const close = authority.indexOf(']');
    if (close < 0) return null;
    host = authority.slice(0, close + 1);
    const after = authority.slice(close + 1);
    if (after !== '') {
      if (!after.startsWith(':')) return null;
      port = after.slice(1);
    }
  } else {
    const colon = authority.lastIndexOf(':');
    if (colon >= 0) {
      host = authority.slice(0, colon);
      port = authority.slice(colon + 1);
    }
    if (/[:[\]]/.test(host)) return null;
  }
  if (host === '' || host === '[]') return null;
  host = host.replace(/[A-Z]/g, (c) => c.toLowerCase());
  if (port !== '') {
    if (!/^[0-9]{1,5}$/.test(port)) return null;
    const n = Number(port);
    if (n < 1 || n > 65535) return null;
    port = n === (scheme === 'https' ? 443 : 80) ? '' : String(n);
  }
  const hash = tail.indexOf('#');
  const noFragment = hash < 0 ? tail : tail.slice(0, hash);
  const question = noFragment.indexOf('?');
  const path = question < 0 ? noFragment : noFragment.slice(0, question);
  const query = question < 0 ? '' : noFragment.slice(question);
  return `${scheme}://${host}${port ? `:${port}` : ''}${path === '' ? '/' : path}${query}`;
}

// The key of a page in one Profile: the first 32 hex of SHA-256 of "<Profile id>\n<canonical address>" in UTF-8, or null when the address has no canonical form or the id is not a node id.
export function iconPageKey(profileId, url) {
  const canonical = canonicalIconUrl(url);
  if (canonical === null || typeof profileId !== 'string' || !PROFILE.test(profileId) || profileId === 'root' || profileId === 'trash') return null;
  return hex32(Buffer.from(`${profileId}\n${canonical}`, 'utf8'));
}
// The key of an image: the first 32 hex of SHA-256 of the PNG bytes.
export const iconImageKey = (png) => hex32(png);

// ---- Records ----

export function parseIconKey(key) {
  let m = IMAGE_KEY.exec(key);
  if (m) return { kind: 'image', id: m[1] };
  m = PAGE_KEY.exec(key);
  return m ? { kind: 'page', id: m[1] } : null;
}
export const iconImageRecordKey = (img) => `icon.${img}`;
export const iconPageRecordKey = (page) => `iconpage.${page}`;

// The PNG signature and an IHDR that says 32 x 32, which is all this package can check of a picture.
export function pngHeaderProblem(png) {
  if (png.length < 33 || !png.subarray(0, 8).equals(PNG_SIGNATURE)) return 'NOT_PNG';
  if (png.readUInt32BE(8) !== 13 || png.toString('latin1', 12, 16) !== 'IHDR') return 'NOT_PNG';
  if (png.readUInt32BE(16) !== ICON_LIMITS.size || png.readUInt32BE(20) !== ICON_LIMITS.size) return 'WRONG_SIZE';
  return null;
}

// The value of `icon.<img>` for these PNG bytes, or null when they cannot travel: not a 32 x 32 PNG, or a value over 4096 bytes.
export function iconImageValue(png) {
  if (pngHeaderProblem(png) || png.length > ICON_LIMITS.pngBytes) return null;
  const value = { v: 1, size: ICON_LIMITS.size, png: b64(png) };
  return Buffer.byteLength(encode(value)) <= ICON_LIMITS.valueBytes ? value : null;
}
export const iconPageValue = (img) => ({ v: 1, img });

// What one `icon.<img>` value is: {kind: 'live', png} | {kind: 'newer'} (an integer v other than 1: kept as it is, never overwritten or deleted) | {kind: 'broken'}.
export function readIconImage(img, value) {
  if (!isObject(value) || !Number.isInteger(value.v)) return { kind: 'broken' };
  if (value.v !== 1) return { kind: 'newer' };
  try {
    if (!exactly(value, ['v', 'size', 'png']) || value.size !== ICON_LIMITS.size || typeof value.png !== 'string') return { kind: 'broken' };
    if (Buffer.byteLength(encode(value)) > ICON_LIMITS.valueBytes) return { kind: 'broken' };
    const png = unb64(value.png, { min: 33, max: ICON_LIMITS.pngBytes });
    if (iconImageKey(png) !== img || pngHeaderProblem(png)) return { kind: 'broken' };
    return { kind: 'live', png };
  } catch {
    return { kind: 'broken' };
  }
}
// What one `iconpage.<page>` value is: {kind: 'live', img} | {kind: 'newer'} | {kind: 'broken'}.
export function readIconPage(value) {
  if (!isObject(value) || !Number.isInteger(value.v)) return { kind: 'broken' };
  if (value.v !== 1) return { kind: 'newer' };
  return exactly(value, ['v', 'img']) && typeof value.img === 'string' && HEX32.test(value.img) ? { kind: 'live', img: value.img } : { kind: 'broken' };
}

// {"icon.<img>": value, "iconpage.<page>": value, ...} to {images: {<img>: reading}, pages: {<page>: reading}}. Keys of anything else are left out. Records are untrusted input.
export function readIconRecords(records) {
  const images = {};
  const pages = {};
  for (const [key, value] of Object.entries(records)) {
    const parsed = parseIconKey(key);
    if (!parsed) continue;
    if (parsed.kind === 'image') setOwn(images, parsed.id, readIconImage(parsed.id, value));
    else setOwn(pages, parsed.id, readIconPage(value));
  }
  return { images, pages };
}

const putOp = (key, value) => ({ op: 'collection.put', collection: 'settings', key, value, scope: 'all' });
const deleteOp = (key) => ({ op: 'collection.delete', collection: 'settings', key });
const command = (name, ops) => ({ actor: { type: 'user', name }, ops });
export const ICON_ACTOR = 'icon-sync';

// One command that writes pages: for each {page, png} the `icon.<img>` record (unless `have` holds the image already) and then the `iconpage.<page>` record. `png` must travel.
export function iconPutCommand(entries, have = []) {
  const ops = [];
  const written = new Set(have);
  for (const { page, png } of entries) {
    const img = iconImageKey(png);
    const value = iconImageValue(png);
    if (!HEX32.test(page) || value === null) throw new Error('this icon cannot be sent');
    if (!written.has(img)) {
      written.add(img);
      ops.push(putOp(iconImageRecordKey(img), value));
    }
    ops.push(putOp(iconPageRecordKey(page), iconPageValue(img)));
  }
  return command(ICON_ACTOR, ops);
}
// The Hub desktop's clean-up: only deletes.
export const iconDeleteCommand = (keys) => command(ICON_ACTOR, keys.map(deleteOp));

// What a joined desktop may send of `settings` for icons: puts of exactly these shapes (a live image record, a live page record, `scope` "all"), every op of the command. The Hub desktop's
// deletes are not among them. A reader's `newer` and `broken` values are not sendable.
export function iconOpsAllowed(ops) {
  if (!Array.isArray(ops) || !ops.length) return false;
  return ops.every((op) => {
    if (!isObject(op) || op.op !== 'collection.put' || op.collection !== 'settings' || typeof op.key !== 'string') return false;
    if (!exactly(op, ['op', 'collection', 'key', 'value', 'scope']) || op.scope !== 'all') return false;
    const key = parseIconKey(op.key);
    if (!key) return false;
    return key.kind === 'image' ? readIconImage(key.id, op.value).kind === 'live' : readIconPage(op.value).kind === 'live';
  });
}
