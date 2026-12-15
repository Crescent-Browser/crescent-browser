// Copyright 2026 Crescent Authors. MIT License.
// Canonical base64 (RFC 4648 §4, padded) and base64url without padding (identifiers, URLs).
export function b64(bytes) { return Buffer.from(bytes).toString('base64'); }
const alphabet = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
export function base64Size(text, { min = 0, max = Infinity, exact } = {}) {
  if (typeof text !== 'string' || text.length % 4 !== 0) throw new Error('bad base64');
  const padding = text.endsWith('==') ? 2 : text.endsWith('=') ? 1 : 0;
  const size = text.length / 4 * 3 - padding;
  if ((exact !== undefined && size !== exact) || size < min || size > max) throw new Error('bad length');
  const digits = padding ? text.slice(0, -padding) : text;
  if (/[^A-Za-z0-9+/]/.test(digits)) throw new Error('bad base64');
  if (padding && alphabet.indexOf(digits.at(-1)) % (padding === 2 ? 16 : 4)) throw new Error('noncanonical base64');
  return size;
}
export function unb64(text, limits) {
  base64Size(text, limits);
  return Buffer.from(text, 'base64');
}
export const b64url = (bytes) => Buffer.from(bytes).toString('base64url');
export function unb64url(text, { exact } = {}) {
  if (typeof text !== 'string' || !/^[A-Za-z0-9_-]*$/.test(text)) throw new Error('bad base64url');
  const bytes = Buffer.from(text, 'base64url');
  if (bytes.toString('base64url') !== text) throw new Error('noncanonical base64url');
  if (exact !== undefined && bytes.length !== exact) throw new Error('bad length');
  return bytes;
}
export const hex = (bytes) => Buffer.from(bytes).toString('hex');
export const unhex = (text) => {
  if (typeof text !== 'string' || !/^([0-9a-f]{2})*$/.test(text)) throw new Error('bad hex');
  return Buffer.from(text, 'hex');
};
