// Copyright 2026 Crescent Authors. MIT License.
// Canonical JSON (CJSON): the one byte encoding every signature, AEAD tag, hash and
// vector in protocol v2 covers. It is RFC 8785 (JCS) restricted so that three
// implementations (this one, the C++ core, and Swift through the core) cannot drift:
//   - numbers are integers in [-(2^53-1), 2^53-1], written without sign for zero, no
//     fraction, no exponent (a ratio is an integer weight, never a float);
//   - every object key matches KEY_PATTERN (ASCII), so "sort by UTF-16 code unit" is
//     "sort by byte";
//   - strings are valid Unicode (no lone surrogates), escaped minimally: \" \\ \b \f \n \r \t,
//     other code points below U+0020 as \u00xx in lower case, everything else literally in UTF-8.
// `parse` is strict: it rejects duplicate keys, floats, exponents, leading zeros, "-0",
// trailing bytes and anything encode would refuse, so encode(parse(x)) is the canonical form of x.

export const KEY_PATTERN = /^[A-Za-z0-9_.:-]{1,64}$/;
export const MAX_SAFE = Number.MAX_SAFE_INTEGER;
// Containers nest at most this deep (the top-level value is depth 0). encode and parse enforce the same limit,
// so nothing a device can seal is something its peers cannot open.
export const MAX_DEPTH = 64;
// `__proto__` is a legal key: a plain assignment would call the inherited setter instead of adding a member.
export function setOwn(object, key, value) {
  Object.defineProperty(object, key, { value, enumerable: true, writable: true, configurable: true });
  return object;
}

export class CJsonError extends Error {
  constructor(message) { super(message); this.name = 'CJsonError'; }
}

function encodeString(value) {
  // In Unicode mode a paired surrogate is a single supplementary code point.
  if (/[\ud800-\udfff]/u.test(value)) throw new CJsonError('lone surrogate');
  return JSON.stringify(value);
}

export function encode(value, depth = 0) {
  if (depth > MAX_DEPTH) throw new CJsonError('nesting too deep');
  if (value === null) return 'null';
  switch (typeof value) {
    case 'boolean': return value ? 'true' : 'false';
    case 'number':
      if (!Number.isSafeInteger(value)) throw new CJsonError('number is not a safe integer');
      return Object.is(value, -0) ? '0' : String(value);
    case 'string': return encodeString(value);
    case 'object': {
      if (Array.isArray(value)) return '[' + value.map((v) => encode(v, depth + 1)).join(',') + ']';
      const proto = Object.getPrototypeOf(value);
      if (proto !== Object.prototype && proto !== null) throw new CJsonError('not a plain object');
      const keys = Object.keys(value);
      for (const k of keys) {
        if (!KEY_PATTERN.test(k)) throw new CJsonError(`key not allowed: ${k}`);
        if (value[k] === undefined) throw new CJsonError(`undefined value for ${k}`);
      }
      keys.sort();
      return '{' + keys.map((k) => encodeString(k) + ':' + encode(value[k], depth + 1)).join(',') + '}';
    }
    default: throw new CJsonError(`cannot encode ${typeof value}`);
  }
}

export const encodeBytes = (value) => Buffer.from(encode(value), 'utf8');

export function parse(input) {
  // a byte-order mark is not JSON: keep it (ignoreBOM) so it fails like any other stray character, the same as the native parser
  const text = typeof input === 'string' ? input : new TextDecoder('utf-8', { fatal: true, ignoreBOM: true }).decode(input);
  let i = 0;
  const fail = (m) => { throw new CJsonError(`${m} at ${i}`); };
  const ws = () => { while (text[i] === ' ' || text[i] === '\t' || text[i] === '\n' || text[i] === '\r') i++; };
  const stringRun = /[^"\\\x00-\x1f]*/y;
  function str() {
    if (text[i] !== '"') fail('expected string');
    const start = i++;
    for (;;) {
      stringRun.lastIndex = i;
      stringRun.test(text);
      i = stringRun.lastIndex;
      if (text[i] === '"') {
        i++;
        const value = JSON.parse(text.slice(start, i));
        if (/[\ud800-\udfff]/u.test(value)) fail('lone surrogate');
        return value;
      }
      if (text[i] !== '\\') fail('unterminated string or control character');
      i++;
      const escape = text[i++];
      if (escape === 'u') {
        if (!/^[0-9a-fA-F]{4}$/.test(text.slice(i, i + 4))) fail('bad \\u escape');
        i += 4;
      } else if (!escape || !'"/\\bfnrt'.includes(escape)) fail('bad escape');
    }
  }
  function num() {
    const m = /^-?(0|[1-9][0-9]*)/.exec(text.slice(i));
    if (!m) fail('bad number');
    const next = text[i + m[0].length];
    if (next === '.' || next === 'e' || next === 'E') fail('fractions and exponents are not allowed');
    if (m[0] === '-0') fail('negative zero');
    const n = Number(m[0]);
    if (!Number.isSafeInteger(n)) fail('integer out of range');
    i += m[0].length;
    return n;
  }
  function val(depth) {
    if (depth > MAX_DEPTH) fail('nesting too deep');
    ws();
    const c = text[i];
    if (c === '{') {
      i++; ws();
      const obj = {};
      if (text[i] === '}') { i++; return obj; }
      for (;;) {
        ws();
        const k = str();
        if (!KEY_PATTERN.test(k)) fail(`key not allowed: ${k}`);
        if (Object.prototype.hasOwnProperty.call(obj, k)) fail(`duplicate key ${k}`);
        ws();
        if (text[i] !== ':') fail('expected :');
        i++;
        setOwn(obj, k, val(depth + 1));
        ws();
        if (text[i] === ',') { i++; continue; }
        if (text[i] === '}') { i++; return obj; }
        fail('expected , or }');
      }
    }
    if (c === '[') {
      i++; ws();
      const arr = [];
      if (text[i] === ']') { i++; return arr; }
      for (;;) {
        arr.push(val(depth + 1));
        ws();
        if (text[i] === ',') { i++; continue; }
        if (text[i] === ']') { i++; return arr; }
        fail('expected , or ]');
      }
    }
    if (c === '"') return str();
    if (text.startsWith('true', i)) { i += 4; return true; }
    if (text.startsWith('false', i)) { i += 5; return false; }
    if (text.startsWith('null', i)) { i += 4; return null; }
    if (c === '-' || (c >= '0' && c <= '9')) return num();
    return fail('unexpected character');
  }
  const result = val(0);
  ws();
  if (i !== text.length) fail('trailing characters');
  return result;
}
