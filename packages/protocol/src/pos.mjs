// Copyright 2026 Crescent Authors. MIT License.
// Sibling order keys. A `pos` is `key` or `key.suffix`:
//   key    - a non-empty string over ALPHABET that does not end in '0' ("fractional index");
//   suffix - 4..8 random characters of ALPHABET that make two keys generated at the same time differ.
// '.' (0x2E) sorts before every ALPHABET character, so comparing whole pos strings byte by byte orders by
// key first and by suffix second, and a key sorts before every longer key that extends it.
// Siblings are ordered by (pos, id). Readers only compare strings; clients generate with `posBetween`.
//
// Bounded allocation: a generated key is at most MAX_KEY characters (a whole pos stays far under the reducer's
// 64). When no key fits between two neighbours (repeated inserts into one gap, or two devices that picked the
// same key and a third inserts between them) the generator throws POS_EXHAUSTED and the client REINDEXES the
// parent: one `node.move` per sibling to the evenly spaced keys of `spread(count)`, at most 256 per command.
export const ALPHABET = '0123456789abcdefghijklmnopqrstuvwxyz';
export const POS_PATTERN = /^[0-9a-z]*[1-9a-z](\.[0-9a-z]{4,8})?$/;
export const MAX_KEY = 24;
export const MAX_REINDEX_OPS = 256;

export class PosError extends Error {
  constructor(message) { super(message); this.name = 'PosError'; this.code = 'POS_EXHAUSTED'; }
}

const digit = (c) => ALPHABET.indexOf(c);

// midpoint(a, b): a string strictly between `a` and `b` (b === null means "no upper bound").
// `a` may be '' (lowest). Neither may end in '0'. Integer arithmetic only. Unbounded: see keyBetween.
export function midpoint(a, b) {
  if (!/^[0-9a-z]*$/.test(a) || (b !== null && !/^[0-9a-z]+$/.test(b))) throw new Error('keys use the characters 0-9a-z');
  if (b !== null && !(a < b)) throw new Error('a must sort before b');
  if (a.endsWith('0') || (b !== null && b.endsWith('0'))) throw new Error('keys never end in 0');
  if (b !== null) {
    let n = 0;
    while ((a[n] ?? '0') === b[n]) n++;
    if (n > 0) return b.slice(0, n) + midpoint(a.slice(n), b.slice(n));
  }
  const da = a ? digit(a[0]) : 0;
  const db = b !== null ? digit(b[0]) : ALPHABET.length;
  if (db - da > 1) return ALPHABET[Math.floor((da + db + 1) / 2)];
  if (b !== null && b.length > 1) return b.slice(0, 1);
  return ALPHABET[da] + midpoint(a.slice(1), null);
}

// keyBetween(before, after): before/after are the `key` part of neighbours (null at an end). Throws POS_EXHAUSTED
// when the result would be longer than MAX_KEY.
export function keyBetween(before, after) {
  const key = midpoint(before ?? '', after ?? null);
  if (key.length > MAX_KEY) throw new PosError(`no key of at most ${MAX_KEY} characters between ${before} and ${after}`);
  return key;
}

export const keyOf = (pos) => pos.split('.')[0];
export const withSuffix = (key, suffix) => `${key}.${suffix}`;
export function comparePos(a, b) { return a < b ? -1 : a > b ? 1 : 0; }

// posBetween(beforePos, afterPos, suffix): the whole position for a new sibling between two neighbours (null at an end).
// `suffix` is 4-8 characters of ALPHABET the caller draws at random. Two neighbours with the same key (concurrent inserts
// into one gap) leave no room: POS_EXHAUSTED, reindex.
export function posBetween(before, after, suffix) {
  if (before !== null && after !== null && before > after) throw new Error('before must not sort after after');
  if (before !== null && after !== null && before === after) throw new PosError('neighbours have the same position');
  const kb = before === null ? null : keyOf(before);
  const ka = after === null ? null : keyOf(after);
  if (kb !== null && ka !== null && kb === ka) throw new PosError('neighbours share a key');
  const pos = withSuffix(keyBetween(kb, ka), suffix);
  if (!POS_PATTERN.test(pos)) throw new Error('suffix must be 4-8 characters of ALPHABET');
  return pos;
}

// spread(count): `count` strictly increasing keys of one length, evenly spaced with room to append, none ending in '0'.
export function spread(count) {
  if (!Number.isInteger(count) || count < 0) throw new Error('count');
  if (count === 0) return [];
  let length = 1;
  while (36 ** length < 4 * count) length++;
  const step = Math.floor((36 ** length) / (count + 1));
  return Array.from({ length: count }, (_, i) => {
    let value = (i + 1) * step;
    if (value % 36 === 0) value += 1;
    return value.toString(36).padStart(length, '0');
  });
}

// reindexCommands(ids, parent): the node.move ops that give ALL of `ids` (siblings in their current order) fresh evenly spaced keys, computed
// once over the whole list and split into commands of at most MAX_REINDEX_OPS ops (apply them in order).
export function reindexCommands(ids, parent) {
  const keys = spread(ids.length);
  const ops = ids.map((id, i) => ({ op: 'node.move', id, parent, pos: keys[i] }));
  const commands = [];
  for (let i = 0; i < ops.length; i += MAX_REINDEX_OPS) commands.push(ops.slice(i, i + MAX_REINDEX_OPS));
  return commands;
}
