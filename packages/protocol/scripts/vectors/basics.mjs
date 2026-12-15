// Copyright 2026 Crescent Authors. MIT License.
import { encode, parse } from '../../src/cjson.mjs';
import { sha256 } from '../../src/crypto.mjs';
import { ALPHABET, MAX_KEY, MAX_REINDEX_OPS, PosError, keyBetween, midpoint, posBetween, reindexCommands, spread } from '../../src/pos.mjs';

export function canonical() {
  const cases = [
    ['key order', '{"b":1,"a":2}'],
    ['whitespace dropped', '{ "a" : [ 1 , 2 , { "c" : null } ] }'],
    ['empty containers', '{"a":{},"b":[]}'],
    ['integers', '{"zero":0,"neg":-12,"big":9007199254740991,"small":-9007199254740991}'],
    ['booleans and null', '[true,false,null]'],
    ['string escapes', '{"s":"quote \\" backslash \\\\ slash \\/ tab \\t newline \\n cr \\r bs \\b ff \\f"}'],
    ['control characters', '{"s":"\\u0001\\u001f\\u007f"}'],
    ['non-ASCII is literal', '{"s":"héllo ✓ 日本語 😀"}'],
    ['escaped non-ASCII is literal after canonicalization', '{"s":"\\u00e9\\ud83d\\ude00"}'],
    ['nested key order', '{"z":{"b":1,"a":{"y":1,"x":2}},"a":[{"d":1,"c":2}]}'],
    ['keys with punctuation', '{"a.b":1,"a:b":2,"a-b":3,"a_b":4,"A":5}'],
  ].map(([name, input]) => ({ name, input, canonical: encode(parse(input)), sha256: sha256(Buffer.from(encode(parse(input)))).toString('hex') }));
  const reject = [
    ['float', '{"a":1.5}'], ['exponent', '{"a":1e3}'], ['integer above 2^53-1', '{"a":9007199254740992}'], ['negative zero', '{"a":-0}'],
    ['leading zero', '{"a":01}'], ['duplicate key', '{"a":1,"a":2}'], ['key with a space', '{"a b":1}'], ['key too long', `{"${'k'.repeat(65)}":1}`],
    ['empty key', '{"":1}'], ['UTF-8 byte-order mark', '', 'efbbbf7b7d'], ['non-ASCII key', '{"é":1}'], ['lone surrogate escape', '{"a":"\\ud800"}'], ['trailing comma', '[1,2,]'],
    ['trailing garbage', '{"a":1} x'], ['single quotes', "{'a':1}"], ['bare word', '{"a":nope}'], ['NaN', '{"a":NaN}'], ['unterminated string', '{"a":"x'],
  ].map(([name, input, inputHex]) => (inputHex ? { name, inputHex } : { name, input }));
  return { description: 'Canonical JSON (SPEC section 2). encode: parse input strictly, write the canonical text; sha256 is over its UTF-8 bytes. reject: parse must fail (an entry with inputHex gives the input as bytes, which a reader decodes as UTF-8 without dropping a byte-order mark).', encode: cases, reject };
}

export function positions() {
  const mid = [
    ['', null], ['', 'i'], ['i', null], ['a', 'b'], ['a', 'a1'], ['a', 'a2'], ['a1', 'a2'], ['az', 'b'], ['z', null], ['zz', null], ['1', '2'], ['1', '11'],
    ['', '1'], ['', '01'.replace(/0+$/, '') || '1'], ['i', 'j'], ['iz', 'j'], ['y', 'z'], ['ab', 'ac'], ['abc', 'abd'], ['a', 'a00001'],
  ].filter(([a, b]) => b === null || a < b).map(([a, b]) => ({ a, b, midpoint: midpoint(a, b) }));
  // Appending 40 times after the last key, prepending 12 times before the first, and inserting 12 times between two neighbours.
  const append = []; let k = keyBetween(null, null); append.push(k);
  for (let i = 0; i < 40; i++) { k = keyBetween(k, null); append.push(k); }
  const prepend = []; k = 'i';
  for (let i = 0; i < 12; i++) { k = keyBetween(null, k); prepend.push(k); }
  const between = []; let lo = 'a'; const hi = 'b';
  for (let i = 0; i < 12; i++) { lo = keyBetween(lo, hi); between.push(lo); }
  const bisect = []; let a = 'a', b = 'a1';
  for (let i = 0; i < 10; i++) { const m = keyBetween(a, b); bisect.push(m); b = m; }

  // Bounded allocation: how many repeated appends/prepends/bisections fit before the generator reports POS_EXHAUSTED.
  const run = (next) => { let n = 0; let last = null; for (;;) { try { last = next(last); n++; } catch (e) { if (!(e instanceof PosError)) throw e; return { count: n, last }; } } };
  const appends = run((last) => keyBetween(last, null));
  const prepends = run((last) => keyBetween(null, last ?? 'i'));
  let bisectHi = 'b';
  const bisects = run((last) => { const m = keyBetween('a', bisectHi); bisectHi = m; return m; });
  const spreads = [0, 1, 2, 3, 9, 10, 36, 100, 256].map((count) => ({ count, keys: spread(count) }));
  for (const sp of spreads) for (let i = 0; i < sp.keys.length; i++) {
    if (sp.keys[i].endsWith('0') || (i && !(sp.keys[i - 1] < sp.keys[i]))) throw new Error('spread is not strictly increasing');
  }
  const pos = [
    { before: null, after: null, suffix: 'abcd' }, { before: 'i.abcd', after: null, suffix: 'wxyz' }, { before: null, after: 'i.abcd', suffix: '1234' }, { before: 'a.aaaa', after: 'b.aaaa', suffix: 'zzzz' },
    { before: 'a', after: 'a1.aaaa', suffix: 'qqqq' }, { before: 'a.zzzz', after: 'ab', suffix: 'abcd12' },
  ].map((c) => ({ ...c, pos: posBetween(c.before, c.after, c.suffix) }));
  const exhausted = [
    { name: 'concurrent inserts chose the same key', before: 'i.aaaa', after: 'i.bbbb', suffix: 'abcd' },
    { name: 'same key, one without a suffix', before: 'i', after: 'i.bbbb', suffix: 'abcd' },
    { name: 'identical neighbouring positions (distinct siblings, same pos)', before: 'i.abcd', after: 'i.abcd', suffix: 'wxyz' },
    { name: 'identical neighbouring positions without a suffix', before: 'k', after: 'k', suffix: 'wxyz' },
    { name: 'no key of at most MAX_KEY characters fits', before: `${'z'.repeat(MAX_KEY)}`, after: null, suffix: 'abcd' },
  ].map((c) => { let code = null; try { posBetween(c.before, c.after, c.suffix); } catch (e) { code = e.code ?? 'ERROR'; } if (code !== 'POS_EXHAUSTED') throw new Error(`position case ${c.name}: ${code}`); return { ...c, expect: 'POS_EXHAUSTED' }; });
  const ids = ['n1', 'n2', 'n3', 'n4', 'n5'];
  const many = Array.from({ length: 600 }, (_, i) => `m${i}`);
  const manyCommands = reindexCommands(many, 'home');
  const flat = manyCommands.flat();
  for (let i = 1; i < flat.length; i++) if (!(flat[i - 1].pos < flat[i].pos)) throw new Error('reindex over several commands must keep one increasing sequence');
  return {
    description: 'Sibling order keys (SPEC section 5). midpoint(a, b): a string strictly between a and b (b null = no upper bound; a may be empty), unbounded. keyBetween is midpoint limited to maxKey characters (POS_EXHAUSTED beyond). append/prepend/between/bisect are repeated applications; every key sorts strictly in sequence. exhaustion: how many repeated operations fit before POS_EXHAUSTED. spread(count): evenly spaced keys of one length for a reindex. pos: posBetween(before, after, suffix) with whole neighbour positions. exhausted: calls that must fail with POS_EXHAUSTED. reindex: reindexCommands gives the node.move ops for ALL siblings in order from ONE spread, cut into commands of at most maxOpsPerCommand (600 siblings -> 256 + 256 + 88, one increasing key sequence).',
    alphabet: ALPHABET,
    maxKey: MAX_KEY,
    midpoint: mid,
    append: { first: append[0], keys: append },
    prepend: { start: 'i', keys: prepend },
    between: { lo: 'a', hi: 'b', keys: between },
    bisect: { a: 'a', b: 'a1', keys: bisect },
    exhaustion: { append: appends, prepend: prepends, bisect: bisects },
    spread: spreads,
    pos, exhausted,
    reindex: { ids, parent: 'home', commands: reindexCommands(ids, 'home'), maxOpsPerCommand: MAX_REINDEX_OPS, many: { count: many.length, commandSizes: manyCommands.map((c) => c.length), firstKeys: flat.slice(0, 3).map((o) => o.pos), lastKeys: flat.slice(-3).map((o) => o.pos) } },
    invalid: [{ a: 'b', b: 'a' }, { a: 'a0', b: 'b' }, { a: 'a', b: 'b0' }, { a: 'a', b: 'a' }],
  };
}
