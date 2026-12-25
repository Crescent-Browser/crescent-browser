// Copyright 2026 Crescent Authors. MIT License.
// The reference form of archive requests (SPEC 6.14): a person asks, on one computer, that a tab open on another be archived there. The keys and values of the records, how they are read
// back, which ops a joined desktop may send for them, and the rule by which the computer that has the tab decides. The C++ core (native/core/sync/archive_request.*) must agree with
// vectors/archive-requests.json.
import { encode, setOwn } from './cjson.mjs';
import { hex } from './b64.mjs';
import { sha256 } from './crypto.mjs';

export const ARCHIVE_LIMITS = {
  open: 100, // open requests in a vault
  ageMs: 7 * 24 * 60 * 60 * 1000, // an older request is dropped by both
  skewMs: 60 * 60 * 1000, // what two clocks may differ by
  silentMs: 14 * 24 * 60 * 60 * 1000, // a computer that has not said for this long that it can do it is not asked
  renewMs: 3 * 24 * 60 * 60 * 1000, // how often it says so
  usedMs: 5 * 60 * 1000, // a tab used this recently is not closed
  valueBytes: 4096,
  ops: 64,
};
export const ARCHIVE_ACTOR = 'archive-request';
// Why a computer kept the tab. A reader takes a word it does not know as `kept`.
export const REFUSALS = ['gone', 'moved', 'pinned', 'split', 'twice', 'unsaved', 'used', 'kept'];

const REQUEST_KEY = /^closetab\.([0-9a-f]{32})$/;
const CAN_KEY = /^closetab\.can\.([A-Za-z0-9_-]{1,51})$/; // (a settings key is at most 64 characters)
const ID = /^[A-Za-z0-9_-]{1,128}$/;
const HEX64 = /^[0-9a-f]{64}$/;
const ANSWER = /^(done|refused:[a-z]{1,16})$/;
const ASK = ['v', 'tab', 'holder', 'url_hash', 'asked_by', 'at'];
const TIME_END = 4102444800000; // 2100
const isObject = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
const exactly = (v, keys) => Object.keys(v).length === keys.length && keys.every((k) => Object.hasOwn(v, k));
const isTime = (v) => Number.isInteger(v) && v > 0 && v < TIME_END;
const isId = (v) => typeof v === 'string' && ID.test(v);

export const archiveUrlHash = (url) => hex(sha256(Buffer.from(url, 'utf8')));
// The key is made from the request, so that a request copied under another key, or changed under its own, is not a request.
export const archiveRequestKey = (r) => `closetab.${hex(sha256(Buffer.from([r.tab, r.holder, r.url_hash, r.asked_by, r.at].join('\n'), 'utf8'))).slice(0, 32)}`;
export const archiveCanKey = (device) => `closetab.can.${device}`;
export const parseArchiveKey = (key) => {
  if (REQUEST_KEY.test(key)) return { kind: 'request' };
  const can = CAN_KEY.exec(key);
  return can ? { kind: 'can', device: can[1] } : null;
};

export const archiveRequest = ({ tab, holder, url, askedBy, at }) => ({ v: 1, tab, holder, url_hash: archiveUrlHash(url), asked_by: askedBy, at });
export const archiveAnswer = (request, answer, answeredAt) => ({ ...request, answer, answered_at: answeredAt });
export const archiveCan = (at) => ({ v: 1, at });

// What one `closetab.<32 hex>` value is: {kind: 'open'} | {kind: 'answered', answer} | {kind: 'newer'} (an integer v other than 1: never overwritten or deleted) | {kind: 'broken'}.
export function readArchiveRequest(key, value) {
  if (!isObject(value) || !Number.isInteger(value.v)) return { kind: 'broken' };
  if (value.v !== 1) return { kind: 'newer' };
  const answered = Object.hasOwn(value, 'answer');
  if (!exactly(value, answered ? [...ASK, 'answer', 'answered_at'] : ASK)) return { kind: 'broken' };
  if (!isId(value.tab) || !isId(value.holder) || !isId(value.asked_by) || value.holder === value.asked_by || !isTime(value.at)) return { kind: 'broken' };
  if (typeof value.url_hash !== 'string' || !HEX64.test(value.url_hash) || archiveRequestKey(value) !== key) return { kind: 'broken' };
  if (!answered) return { kind: 'open' };
  if (typeof value.answer !== 'string' || !ANSWER.test(value.answer) || !isTime(value.answered_at)) return { kind: 'broken' };
  const why = value.answer.slice(8);
  return { kind: 'answered', answer: value.answer === 'done' || REFUSALS.includes(why) ? value.answer : 'refused:kept' };
}
// The time in a `closetab.can.<device>` value, or null.
export const readArchiveCan = (value) => (isObject(value) && value.v === 1 && exactly(value, ['v', 'at']) && isTime(value.at) ? value.at : null);

// {key: value} of the settings collection to {requests: {key: reading}, can: {device: at}}. Other keys are left out. Records are untrusted input.
export function readArchiveRecords(records) {
  const requests = {};
  const can = {};
  for (const [key, value] of Object.entries(records)) {
    const parsed = parseArchiveKey(key);
    if (!parsed) continue;
    if (parsed.kind === 'request') setOwn(requests, key, readArchiveRequest(key, value));
    else if (readArchiveCan(value) !== null) setOwn(can, parsed.device, readArchiveCan(value));
  }
  return { requests, can };
}

// Whether a request made at `at` still counts at `now`.
export const archiveInDate = (at, now) => at > now - ARCHIVE_LIMITS.ageMs && at <= now + ARCHIVE_LIMITS.skewMs;
// Whether a computer whose `closetab.can` says `at` (null: none) may be asked at `now`.
export const archiveMayAsk = (at, now) => at !== null && at > now - ARCHIVE_LIMITS.silentMs && at <= now + ARCHIVE_LIMITS.skewMs;

// What the computer `self` does with one request: 'ignore' (nothing, ever), 'wait' (looked at again later), 'archive', or the answer 'refused:<why>'.
// `members`: the ids of the active members. `handled`: this key was acted on or answered here before. `fresh`: the request was read right after a pull that reached the end of the journal.
// `tab`: what this computer has of the tab: {ready, count, pinned, split, today, url, archivable, toLose, usedLately}: `ready` says its Profile has a window here and all its tabs are
// there, `count` is how many tabs have the id, and the rest is about the one that has it.
export function archiveHolderStep({ key, value, self, members, now, handled, fresh, tab }) {
  if (readArchiveRequest(key, value).kind !== 'open' || value.holder !== self || !members.includes(value.asked_by)) return 'ignore';
  if (handled || !archiveInDate(value.at, now)) return 'ignore';
  if (!fresh || !tab.ready) return 'wait';
  if (tab.count === 0) return 'refused:gone';
  if (tab.count > 1) return 'refused:twice';
  if (tab.pinned) return 'refused:pinned';
  if (tab.split) return 'refused:split';
  if (!tab.today) return 'refused:kept';
  if (archiveUrlHash(tab.url) !== value.url_hash) return 'refused:moved';
  if (tab.toLose) return 'refused:unsaved';
  if (tab.usedLately) return 'refused:used';
  return tab.archivable ? 'archive' : 'refused:kept';
}

const command = (ops) => ({ actor: { type: 'user', name: ARCHIVE_ACTOR }, ops });
export const archivePutCommand = (key, value) => command([{ op: 'collection.put', collection: 'settings', key, value, scope: 'all' }]);
export const archiveDeleteCommand = (keys) => command(keys.map((key) => ({ op: 'collection.delete', collection: 'settings', key })));

// What the joined desktop `self` may send: a request of its own, an answer to one that names it, what it can do under its own key, and the deletion of a request or of its own `can` record.
export function archiveOpsAllowed(ops, self) {
  if (!Array.isArray(ops) || !ops.length || ops.length > ARCHIVE_LIMITS.ops || !isId(self)) return false;
  return ops.every((op) => {
    if (!isObject(op) || op.collection !== 'settings' || typeof op.key !== 'string') return false;
    const key = parseArchiveKey(op.key);
    if (!key || (key.kind === 'can' && key.device !== self)) return false;
    if (op.op === 'collection.delete') return exactly(op, ['op', 'collection', 'key']);
    if (op.op !== 'collection.put' || !exactly(op, ['op', 'collection', 'key', 'value', 'scope']) || op.scope !== 'all') return false;
    if (Buffer.byteLength(encode(op.value)) > ARCHIVE_LIMITS.valueBytes) return false;
    if (key.kind === 'can') return readArchiveCan(op.value) !== null;
    const read = readArchiveRequest(op.key, op.value).kind;
    return (read === 'open' && op.value.asked_by === self) || (read === 'answered' && op.value.holder === self);
  });
}
