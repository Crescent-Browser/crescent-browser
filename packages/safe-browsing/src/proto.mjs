// Copyright 2026 Crescent Authors. MIT License.
// The little of the protocol buffer wire format the Safe Browsing v4 messages use: varints and
// length-delimited fields. Fixed-width fields are skipped when read and never written.

const VARINT = 0;
const FIXED64 = 1;
const BYTES = 2;
const FIXED32 = 5;

export class ProtoError extends Error {}

function readVarint(bytes, at) {
  let value = 0n;
  let shift = 0n;
  for (let i = 0; i < 10; i++) {
    if (at >= bytes.length) throw new ProtoError('truncated varint');
    const byte = bytes[at++];
    value |= BigInt(byte & 0x7f) << shift;
    if (!(byte & 0x80)) return [value, at];
    shift += 7n;
  }
  throw new ProtoError('varint too long');
}

// Fields by number: varints as Numbers (int64 read as signed), bytes as Uint8Array views.
export function decode(bytes) {
  if (!(bytes instanceof Uint8Array)) throw new ProtoError('not bytes');
  const fields = new Map();
  let at = 0;
  while (at < bytes.length) {
    let key;
    [key, at] = readVarint(bytes, at);
    const field = Number(key >> 3n);
    const type = Number(key & 7n);
    if (field < 1) throw new ProtoError('bad field number');
    let value;
    if (type === VARINT) {
      let raw;
      [raw, at] = readVarint(bytes, at);
      value = Number(BigInt.asIntN(64, raw));
    } else if (type === BYTES) {
      let size;
      [size, at] = readVarint(bytes, at);
      if (size > BigInt(bytes.length - at)) throw new ProtoError('truncated field');
      value = bytes.subarray(at, at + Number(size));
      at += Number(size);
    } else if (type === FIXED64 || type === FIXED32) {
      at += type === FIXED64 ? 8 : 4;
      if (at > bytes.length) throw new ProtoError('truncated field');
      continue;
    } else {
      throw new ProtoError('unsupported wire type');
    }
    if (!fields.has(field)) fields.set(field, []);
    fields.get(field).push(value);
  }
  return fields;
}

// Repeated varints may also come packed in one length-delimited field.
export function varints(fields, field) {
  const out = [];
  for (const value of fields.get(field) ?? []) {
    if (typeof value === 'number') { out.push(value); continue; }
    let at = 0;
    while (at < value.length) {
      let raw;
      [raw, at] = readVarint(value, at);
      out.push(Number(BigInt.asIntN(64, raw)));
    }
  }
  return out;
}

export const first = (fields, field) => fields.get(field)?.at(-1);
export const all = (fields, field) => fields.get(field) ?? [];

function pushVarint(out, value) {
  let n = BigInt.asUintN(64, BigInt(value));
  while (n > 0x7fn) {
    out.push(Number(n & 0x7fn) | 0x80);
    n >>= 7n;
  }
  out.push(Number(n));
}

export class Writer {
  #parts = [];
  #size = 0;

  #push(bytes) {
    this.#parts.push(bytes);
    this.#size += bytes.length;
  }

  varint(field, value) {
    if (value === undefined || value === null) return this;
    if (!Number.isSafeInteger(value)) throw new ProtoError('not an integer');
    const out = [];
    pushVarint(out, (field << 3) | VARINT);
    pushVarint(out, value);
    this.#push(Uint8Array.from(out));
    return this;
  }

  bytes(field, value) {
    if (value === undefined || value === null) return this;
    const out = [];
    pushVarint(out, (field << 3) | BYTES);
    pushVarint(out, value.length);
    this.#push(Uint8Array.from(out));
    this.#push(value);
    return this;
  }

  message(field, writer) {
    return writer ? this.bytes(field, writer.finish()) : this;
  }

  finish() {
    const out = new Uint8Array(this.#size);
    let at = 0;
    for (const part of this.#parts) {
      out.set(part, at);
      at += part.length;
    }
    return out;
  }
}
