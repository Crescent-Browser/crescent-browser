import test from 'node:test';
import assert from 'node:assert/strict';
import { encode, parse, CJsonError, MAX_DEPTH } from '../src/cjson.mjs';
import { sha256 } from '../src/crypto.mjs';
import { ALPHABET, MAX_KEY, MAX_REINDEX_OPS, PosError, keyBetween, midpoint, posBetween, reindexCommands, spread } from '../src/pos.mjs';
import { vectors } from './helpers.mjs';

test('canonical JSON vectors: strict parse then canonical text and its hash', () => {
  const v = vectors('canonical-json.json');
  for (const c of v.encode) {
    assert.equal(encode(parse(c.input)), c.canonical, c.name);
    assert.equal(sha256(Buffer.from(c.canonical)).toString('hex'), c.sha256, c.name);
    assert.equal(encode(parse(c.canonical)), c.canonical, `${c.name}: canonical form is a fixed point`);
  }
  for (const c of v.reject) assert.throws(() => parse(c.inputHex !== undefined ? Buffer.from(c.inputHex, 'hex') : c.input), CJsonError, c.name);
});
test('canonical JSON: __proto__ is an ordinary key and nesting is limited the same way on both sides', () => {
  const parsed = parse('{"__proto__":{"a":1},"b":2}');
  assert.deepEqual(Object.keys(parsed), ['__proto__', 'b']);
  assert.equal(Object.getPrototypeOf(parsed), Object.prototype);
  assert.equal(encode(parsed), '{"__proto__":{"a":1},"b":2}');
  assert.throws(() => parse('{"a":1,"__proto__":1,"__proto__":2}'), CJsonError);
  // The top-level value is depth 0; a container may sit at depth MAX_DEPTH but nothing deeper.
  const deep = (n) => '['.repeat(n) + ']'.repeat(n);
  assert.equal(encode(parse(deep(MAX_DEPTH + 1))), deep(MAX_DEPTH + 1));
  assert.throws(() => parse(deep(MAX_DEPTH + 2)), CJsonError);
  let nested = []; for (let i = 0; i < MAX_DEPTH; i++) nested = [nested];
  assert.doesNotThrow(() => encode(nested));
  assert.throws(() => encode([nested]), CJsonError);
});
test('encode refuses what cannot be canonical', () => {
  assert.throws(() => encode(1.5));
  assert.throws(() => encode(2 ** 53));
  assert.throws(() => encode(NaN));
  assert.throws(() => encode({ 'a b': 1 }));
  assert.throws(() => encode({ a: undefined }));
  assert.throws(() => encode('\ud800'));
  assert.throws(() => encode(new Date()));
  assert.equal(encode(-0), '0');
});

test('position key vectors', () => {
  const v = vectors('positions.json');
  assert.equal(v.alphabet, ALPHABET);
  assert.equal(v.maxKey, MAX_KEY);
  for (const c of v.midpoint) assert.equal(midpoint(c.a, c.b), c.midpoint, `${c.a} ${c.b}`);
  let k = v.append.first;
  assert.equal(k, keyBetween(null, null));
  for (const expected of v.append.keys.slice(1)) { k = keyBetween(k, null); assert.equal(k, expected); }
  k = v.prepend.start;
  for (const expected of v.prepend.keys) { k = keyBetween(null, k); assert.equal(k, expected); }
  let lo = v.between.lo;
  for (const expected of v.between.keys) { lo = keyBetween(lo, v.between.hi); assert.equal(lo, expected); }
  let hi = v.bisect.b;
  for (const expected of v.bisect.keys) { const m = keyBetween(v.bisect.a, hi); assert.equal(m, expected); hi = m; }
  for (const bad of v.invalid) assert.throws(() => midpoint(bad.a, bad.b), bad.a + ' ' + bad.b);
  // how far repeated operations go before the generator reports exhaustion
  const until = (next) => { let n = 0, last = null; for (;;) { try { last = next(last); n++; } catch (e) { assert.ok(e instanceof PosError); return { count: n, last }; } } };
  assert.deepEqual(until((last) => keyBetween(last, null)), v.exhaustion.append);
  assert.deepEqual(until((last) => keyBetween(null, last ?? 'i')), v.exhaustion.prepend);
  let bh = 'b';
  assert.deepEqual(until(() => { const m = keyBetween('a', bh); bh = m; return m; }), v.exhaustion.bisect);
  for (const sp of v.spread) assert.deepEqual(spread(sp.count), sp.keys, `spread ${sp.count}`);
  for (const c of v.pos) assert.equal(posBetween(c.before, c.after, c.suffix), c.pos);
  for (const c of v.exhausted) assert.throws(() => posBetween(c.before, c.after, c.suffix), (e) => e.code === c.expect, c.name);
  assert.deepEqual(reindexCommands(v.reindex.ids, v.reindex.parent), v.reindex.commands);
  const many = reindexCommands(Array.from({ length: v.reindex.many.count }, (_, i) => `m${i}`), 'home');
  assert.deepEqual(many.map((c) => c.length), v.reindex.many.commandSizes);
  assert.ok(many.every((c) => c.length <= v.reindex.maxOpsPerCommand && c.length <= MAX_REINDEX_OPS));
  const flat = many.flat();
  assert.deepEqual(flat.slice(0, 3).map((o) => o.pos), v.reindex.many.firstKeys);
  assert.deepEqual(flat.slice(-3).map((o) => o.pos), v.reindex.many.lastKeys);
  for (let i = 1; i < flat.length; i++) assert.ok(flat[i - 1].pos < flat[i].pos, 'one increasing sequence across the commands');
});
test('position keys: random insertions with reindexing stay ordered, bounded and valid for the reducer', () => {
  let seed = 12345;
  const rnd = (n) => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed % n; };
  const suffix = () => Array.from({ length: 4 }, () => ALPHABET[rnd(36)]).join('');
  const list = []; // whole positions, in order
  let reindexes = 0;
  const insert = (at) => {
    for (let attempt = 0; attempt < 2; attempt++) {
      try { return posBetween(list[at - 1] ?? null, list[at] ?? null, suffix()); } catch (e) {
        if (!(e instanceof PosError)) throw e;
        reindexes++;
        const keys = spread(list.length);
        for (let i = 0; i < list.length; i++) list[i] = `${keys[i]}.${suffix()}`;
      }
    }
    throw new Error('reindexing did not make room');
  };
  for (let i = 0; i < 6000; i++) {
    // mostly appends and inserts into one hot gap, the worst cases for a midpoint generator
    const at = i % 3 === 0 ? list.length : i % 3 === 1 ? Math.min(list.length, 1) : rnd(list.length + 1);
    const pos = insert(at);
    list.splice(at, 0, pos);
    assert.match(pos, /^[0-9a-z]*[1-9a-z]\.[0-9a-z]{4}$/);
    assert.ok(pos.length <= 64);
    if (at > 0) assert.ok(list[at - 1] < pos);
    if (at < list.length - 1) assert.ok(pos < list[at + 1]);
  }
  assert.ok(reindexes > 0, 'the run reached exhaustion and recovered');
  for (let i = 1; i < list.length; i++) assert.ok(list[i - 1] < list[i]);
});

test('position arithmetic refuses characters outside the alphabet', () => {
  assert.throws(() => midpoint('A', null));
  assert.throws(() => midpoint('a', 'b!'));
  assert.throws(() => midpoint('é', null));
});
